// SPDX-License-Identifier: MPL-2.0
/// @file DeterministicMath.cpp
/// @brief Implementation of the deterministic math primitives.

#include "SagaEngine/Math/DeterministicMath.h"

#include <array>
#include <cfenv>
#include <cmath>

// Disable fused-multiply-add expansion so the polynomial kernels evaluate in
// strictly left-to-right order.  Without this the compiler is free to fuse
// expressions and different targets land on different bit patterns.
#if defined(_MSC_VER)
    #pragma fp_contract(off)
#elif defined(__clang__) || defined(__GNUC__)
    #pragma STDC FP_CONTRACT OFF
#endif

namespace SagaEngine::Math::Deterministic
{

// ─── Rounding mode lock ──────────────────────────────────────────────────────

bool LockRoundingModeToNearest() noexcept
{
    // fesetround returns 0 on success; any non-zero result means the platform
    // rejected the mode and we cannot guarantee determinism on this thread.
    return std::fesetround(FE_TONEAREST) == 0;
}

bool IsRoundingModeDeterministic() noexcept
{
    return std::fegetround() == FE_TONEAREST;
}

// ─── Compiler fence helper ───────────────────────────────────────────────────

namespace
{

/// Force a value through a volatile stack slot so the optimiser cannot fold
/// it into a fused instruction.  Used as a poor-man's barrier between the
/// polynomial steps below.
[[nodiscard]] inline float Fence(float value) noexcept
{
    volatile float slot = value;
    return slot;
}

} // namespace

// ─── Sqrt ────────────────────────────────────────────────────────────────────

float Sqrt(float value) noexcept
{
    // std::sqrt is correctly rounded by the IEEE-754 standard on any
    // compliant implementation.  The Fence call exists only to stop the
    // compiler from re-associating a surrounding expression with the sqrt,
    // which is what actually causes cross-target drift in practice.
    return std::sqrt(Fence(value < 0.0f ? 0.0f : value));
}

namespace
{
struct ReducedAngle
{
    double radians;
    unsigned quadrant;
};

/// Reduce to the nearest quarter turn and a residual in [-pi/4, pi/4].
/// The input is a finite, non-negative binary32 magnitude.
[[nodiscard]] ReducedAngle ReduceAngle(float magnitude) noexcept
{
    if (magnitude <= kQuarterPi) return {magnitude, 0};

    // Fixed-point Payne-Hanek reduction. The 192 fractional bits of 2/pi
    // cover even the largest float exponent with 64 bits left for the phase.
    constexpr std::uint32_t twoOverPi[] = {
        0xa2f9836e, 0x4e441529, 0xfc2757d1, 0xf534ddc0, 0xdb629599, 0x3c439041
    };
    int exponent = 0;
    const float fraction = std::frexp(magnitude, &exponent);
    constexpr int digits = std::numeric_limits<float>::digits;
    static_assert(digits == 24 && std::numeric_limits<float>::max_exponent == 128);
    const auto mantissa = static_cast<std::uint64_t>(std::ldexp(fraction, digits));

    // One quarter turn equals 2^62 units. Unsigned wrap drops whole turns.
    constexpr std::uint64_t quarter = std::uint64_t{1} << 62;
    std::uint64_t phase = 0;
    int shift = exponent - digits + 62;
    for (const auto word : twoOverPi)
    {
        shift -= 32;
        if (shift >= 64) continue;
        if (shift <= -64) break;
        const std::uint64_t product = mantissa * word;
        phase += shift >= 0 ? product << shift : product >> -shift;
    }

    // Bias by half a quadrant to round to the nearest axis, then undo
    // the bias in signed arithmetic to recover the small residual angle.
    constexpr std::int64_t bias = quarter / 2;
    phase += bias;
    const auto residual = static_cast<std::int64_t>(phase % quarter) - bias;
    return {static_cast<double>(residual) * (kHalfPiD / quarter),
            static_cast<unsigned>(phase / quarter)};
}

[[nodiscard]] float EvaluateTrig(float radians, bool cosine) noexcept
{
    if (!std::isfinite(radians)) return std::numeric_limits<float>::quiet_NaN();
    const auto angle = ReduceAngle(std::abs(radians));
    const unsigned quadrant = (angle.quadrant + (cosine ? 1u : 0u)) % 4;
    const bool useCosine = (quadrant % 2) != 0;

    // Taylor coefficients in descending order, evaluated only on the
    // reduced interval. Both kernels have the same number of terms.
    constexpr std::array<double, 6> sinCoefficients{
        -1.0 / 39916800, 1.0 / 362880, -1.0 / 5040, 1.0 / 120, -1.0 / 6, 1.0
    };
    constexpr std::array<double, 6> cosCoefficients{
        -1.0 / 3628800, 1.0 / 40320, -1.0 / 720, 1.0 / 24, -1.0 / 2, 1.0
    };
    const auto& coefficients = useCosine ? cosCoefficients : sinCoefficients;
    const double square = angle.radians * angle.radians;
    double value = coefficients.front();
    for (std::size_t i = 1; i < coefficients.size(); ++i)
    {
        // Force the same multiplication rounding on FMA and scalar builds.
        const volatile double product = value * square;
        value = product + coefficients[i];
    }
    if (!useCosine) value *= angle.radians;
    if (quadrant >= 2) value = -value;
    if (!cosine && std::signbit(radians)) value = -value;
    return static_cast<float>(value);
}
} // namespace

float Sin(float radians) noexcept
{
    return EvaluateTrig(radians, false);
}

float Cos(float radians) noexcept
{
    return EvaluateTrig(radians, true);
}

// ─── Atan2 ───────────────────────────────────────────────────────────────────

float Atan2(float y, float x) noexcept
{
    // Use the CORDIC-style identity atan2(y, x) = atan(y/x) with quadrant
    // fix-up.  atan is approximated by the Abramowitz & Stegun polynomial
    // 4.4.49, which is exact to 2e-4 and evaluates purely in float so every
    // compiler produces bit-identical output for the same input.

    if (x == 0.0f && y == 0.0f)
        return 0.0f;

    const float ax = std::fabs(x);
    const float ay = std::fabs(y);
    const float a  = ax > ay ? ay / ax : ax / ay;      // |ratio| ∈ [0, 1]
    const float a2 = a * a;

    // Polynomial for atan(a) on [0, 1].
    float r = ((-0.0464964749f * a2 + 0.15931422f) * a2 - 0.327622764f) * a2 * a + a;

    if (ay > ax)   r = kHalfPi - r;
    if (x  < 0.0f) r = kPi     - r;
    if (y  < 0.0f) r = -r;

    return r;
}

} // namespace SagaEngine::Math::Deterministic
