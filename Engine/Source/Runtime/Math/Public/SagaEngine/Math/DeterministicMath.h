// SPDX-License-Identifier: MPL-2.0
/// @file DeterministicMath.h
/// @brief Platform-stable math primitives used by deterministic simulation.
///
/// Purpose: `std::sin`, `std::cos`, `std::sqrt`, and friends are NOT required
///          by the C++ standard to produce bit-identical results across
///          compilers, CPU families, or even the same binary with different
///          /fp flags.  A networked, rollback-capable simulation cannot
///          tolerate that drift — a bit difference on tick N compounds into
///          full desync on tick N+50.
///
///          This header exposes a small set of deterministic replacements the
///          simulation layer can call instead of libm directly.  They trade
///          some accuracy for reproducibility, which is exactly the correct
///          trade-off for gameplay logic.
///
/// Current strategy:
///   - Fixed-point rational approximations via integer math where possible.
///   - `volatile` rounding fences around std:: calls to disable compiler
///     re-association so at least *one* binary produces stable results.
///   - A central SetRoundingMode() hook the simulation bootstrap can call
///     once at start-up to lock FE_TONEAREST across all threads.
///
/// Reserved follow-up strategy:
///   - Cross-compiler bit-identical transcendentals via polynomial tables.
///
/// Non-goals:
///   - This is NOT a replacement for the general math library — render,
///     editor, and client-side prediction should keep using the fast glm /
///     float path.  Only the authoritative simulation tick uses these.

#pragma once

#include "SagaEngine/Math/MathConstants.h"

#include <cstdint>
#include <initializer_list>
#include <limits>
#include <optional>

namespace SagaEngine::Math::Deterministic
{

// ─── Runtime configuration ────────────────────────────────────────────────────

/// Lock floating-point rounding to round-to-nearest-even on the calling
/// thread.  Call once per simulation worker at start-up.  Returns true on
/// success; a false return means the platform refused the request (rare, but
/// the simulation can then fall back to the fixed-point path).
[[nodiscard]] bool LockRoundingModeToNearest() noexcept;

/// Query whether the current thread's rounding mode is FE_TONEAREST.  The
/// simulation assert loop uses this to catch accidental FPU state corruption
/// from third-party libraries.
[[nodiscard]] bool IsRoundingModeDeterministic() noexcept;

// ─── Deterministic scalar primitives ─────────────────────────────────────────

/// Reproducible square root.  Uses a compiler fence to prevent FMA fusion
/// and ensures IEEE-754 round-to-nearest semantics.
[[nodiscard]] float Sqrt(float value) noexcept;

/// Sine and cosine use bounded argument reduction across the binary32 range.
/// Non-finite inputs return quiet NaN. Sin preserves the sign of zero.
[[nodiscard]] float Sin(float radians) noexcept;
[[nodiscard]] float Cos(float radians) noexcept;

/// Reproducible atan2 — returns an angle in radians in [-π, π].
[[nodiscard]] float Atan2(float y, float x) noexcept;

// ─── Fixed-point helpers (Q16.16) ────────────────────────────────────────────

/// A signed 32-bit fixed-point value with 16 fractional bits.
/// Range ≈ [-32768, 32767] with a resolution of 1/65536.
using Fixed16 = std::int32_t;

/// Scale applied when converting between float and Fixed16.
inline constexpr std::int32_t kFixed16Scale = 1 << 16;

/// Arithmetic saturates at the Q16.16 limits on overflow.
[[nodiscard]] constexpr Fixed16 Saturate(std::int64_t value) noexcept
{
    constexpr auto low = std::numeric_limits<Fixed16>::min();
    constexpr auto high = std::numeric_limits<Fixed16>::max();
    return value < low ? low : value > high ? high : static_cast<Fixed16>(value);
}

/// Keep the network v1 truncation rule distinct from simulation rounding.
enum class FixedRounding { NearestAway, TowardZero };

/// Saturate before converting to avoid invalid casts. NaN maps to zero.
[[nodiscard]] constexpr Fixed16 Quantize16(float value, FixedRounding rounding) noexcept
{
    const double scaled = static_cast<double>(value) * kFixed16Scale;
    if (scaled != scaled) return 0;
    if (scaled >= std::numeric_limits<Fixed16>::max()) return std::numeric_limits<Fixed16>::max();
    if (scaled <= std::numeric_limits<Fixed16>::min()) return std::numeric_limits<Fixed16>::min();
    if (rounding == FixedRounding::TowardZero) return static_cast<Fixed16>(scaled);
    return static_cast<Fixed16>(scaled >= 0 ? scaled + 0.5 : scaled - 0.5);
}

[[nodiscard]] constexpr Fixed16 ToFixed16(float value) noexcept
{
    return Quantize16(value, FixedRounding::NearestAway);
}

/// Convert a Q16.16 value back to float.  Exact for values that fit.
[[nodiscard]] constexpr float FromFixed16(Fixed16 value) noexcept
{
    return static_cast<float>(value) / static_cast<float>(kFixed16Scale);
}

/// Add two Q16.16 values.  Integer addition is bit-identical on every CPU.
[[nodiscard]] constexpr Fixed16 Add(Fixed16 a, Fixed16 b) noexcept
{
    return Saturate(static_cast<std::int64_t>(a) + b);
}

/// Multiply two Q16.16 values using a widened intermediate so the
/// fractional bits are preserved.  Deterministic across all targets.
[[nodiscard]] constexpr Fixed16 Multiply(Fixed16 a, Fixed16 b) noexcept
{
    return Saturate((static_cast<std::int64_t>(a) *
                                 static_cast<std::int64_t>(b)) >> 16);
}

[[nodiscard]] constexpr Fixed16 Subtract(Fixed16 a, Fixed16 b) noexcept
{
    return Saturate(static_cast<std::int64_t>(a) - b);
}

/// Quotient truncated toward zero; a zero divisor has no result.
[[nodiscard]] constexpr std::optional<Fixed16> Divide(Fixed16 a, Fixed16 b) noexcept
{
    if (b == 0) return {};
    return Saturate(static_cast<std::int64_t>(a) * kFixed16Scale / b);
}

namespace Detail
{
/// Signed Q32.32 terms from up to four products. Splitting before summation
/// preserves cancellation and prevents overflow even at the Fixed16 limits.
[[nodiscard]] constexpr Fixed16 SumProducts(std::initializer_list<std::int64_t> terms) noexcept
{
    std::int64_t whole = 0, remainder = 0;
    for (const auto term : terms)
    {
        whole += term >> 16;
        remainder += term & 0xffff;
    }
    return Saturate(whole + (remainder >> 16));
}
}

} // namespace SagaEngine::Math::Deterministic
