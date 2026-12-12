// SPDX-License-Identifier: MPL-2.0
/// @file DeterministicVectors.h
/// @brief Integer vector, quaternion and position math for reproducible ticks.
/// Float and double conversions are explicit presentation boundaries.

#pragma once

#include "SagaEngine/Math/Fixed32.h"
#include "SagaEngine/Math/Vec3d.h"
#include "SagaEngine/Math/Quat.h"

#include <array>
#include <cstdint>

namespace SagaEngine::Math::Deterministic
{

namespace Detail
{
constexpr U64 Square(Fixed16 x) noexcept { return U64(I64(x) * x); }

/// Each normalized component is rounded once, ties away from zero. Find
/// floor(2 * abs(component) * scale / length) by comparing squared integers.
/// Four INT32_MIN components give exactly 2^64, handled as a carry.
template<std::size_t N>
constexpr std::optional<std::array<Fixed16, N>> Unit(std::array<Fixed16, N> v, bool nearest = true) noexcept
{
    static_assert(N == 3 || N == 4);
    U64 sum = 0;
    for (auto x : v) sum += Square(x);
    if (!sum && v[0] == 0) return {};
    for (auto& x : v)
    {
        if (!x) continue;
        const U64 twice = Magnitude(x) << 17;
        const Product target = FullProduct(twice, twice);
        U64 q = 0;
        for (U64 bit = U64{1} << 17; bit; bit >>= 1)
        {
            const U64 square = (q | bit) * (q | bit);
            const Product trial = sum ? FullProduct(square, sum) : Product{square, 0};
            if (trial.hi < target.hi || (trial.hi == target.hi && trial.lo <= target.lo)) q |= bit;
        }
        const auto rounded = static_cast<Fixed16>((q + (nearest ? 1 : 0)) >> 1);
        x = x < 0 ? -rounded : rounded;
    }
    return v;
}
} // namespace Detail

// ─── FixedVec3 ──────────────────────────────────────────────────────────────

/// Q16.16 3-component vector.  `x`, `y`, `z` store their value * 65536
/// as a signed 32-bit integer.  Range: approximately ±32767.99 — plenty
/// for an MMO's world space if you centre each shard at its own origin.
struct FixedVec3
{
    Fixed16 x = 0;
    Fixed16 y = 0;
    Fixed16 z = 0;

    // ── Construction ──────────────────────────────────────────────────────

    constexpr FixedVec3() noexcept = default;

    constexpr FixedVec3(Fixed16 xf, Fixed16 yf, Fixed16 zf) noexcept
        : x(xf), y(yf), z(zf) {}

    /// Construct from a float Vec3.  This is the *only* place float
    /// can flow into a FixedVec3 — every other entry point must come
    /// from integer state so determinism holds.
    [[nodiscard]] static constexpr FixedVec3 FromFloat(const Vec3& v) noexcept
    {
        return { ToFixed16(v.x), ToFixed16(v.y), ToFixed16(v.z) };
    }

    /// Lossy round-trip back to float.  Used only on the boundaries
    /// (serialisation, rendering) and never inside the sim loop.
    [[nodiscard]] constexpr Vec3 ToFloat() const noexcept
    {
        return { FromFixed16(x), FromFixed16(y), FromFixed16(z) };
    }

    // ── Arithmetic ────────────────────────────────────────────────────────

    [[nodiscard]] constexpr FixedVec3 operator+(const FixedVec3& o) const noexcept
    {
        return { Add(x, o.x), Add(y, o.y), Add(z, o.z) };
    }

    [[nodiscard]] constexpr FixedVec3 operator-(const FixedVec3& o) const noexcept
    {
        return { Subtract(x, o.x), Subtract(y, o.y), Subtract(z, o.z) };
    }

    [[nodiscard]] constexpr FixedVec3 operator*(Fixed16 scalar) const noexcept
    {
        return { Multiply(x, scalar), Multiply(y, scalar), Multiply(z, scalar) };
    }

    constexpr FixedVec3& operator+=(const FixedVec3& o) noexcept
    {
        x = Add(x, o.x);
        y = Add(y, o.y);
        z = Add(z, o.z);
        return *this;
    }

    // ── Geometric primitives ──────────────────────────────────────────────

    /// Dot product.  Widens to int64 internally so intermediate
    /// products don't overflow Q16.16 range — the caller then sees a
    /// clamped Q16.16 result.  Two orthogonal unit vectors at the
    /// extreme of the range cannot overflow the int64 accumulator.
    [[nodiscard]] constexpr Fixed16 Dot(const FixedVec3& o) const noexcept
    {
        const std::int64_t xx = static_cast<std::int64_t>(x) * o.x;
        const std::int64_t yy = static_cast<std::int64_t>(y) * o.y;
        const std::int64_t zz = static_cast<std::int64_t>(z) * o.z;
        return Detail::SumProducts({xx, yy, zz});
    }

    /// Squared magnitude.  Keep in Fixed16 instead of going up to the
    /// natural int64 product: saturating here lets downstream callers
    /// compare magnitudes without worrying about mixed widths.
    [[nodiscard]] constexpr Fixed16 MagnitudeSq() const noexcept
    {
        return Dot(*this);
    }

    /// Exact squared length in raw units. Three signed 32-bit squares fit
    /// in uint64_t even when the Q16.16 result of MagnitudeSq saturates.
    [[nodiscard]] constexpr std::uint64_t SquaredRaw() const noexcept
    {
        return Detail::Square(x) + Detail::Square(y) + Detail::Square(z);
    }

    [[nodiscard]] constexpr Fixed16 Length() const noexcept
    {
        return Saturate(static_cast<std::int64_t>(Detail::IntegerRoot(SquaredRaw())));
    }

    [[nodiscard]] constexpr std::optional<FixedVec3> Normalized() const noexcept
    {
        const auto v = Detail::Unit(std::array{x,y,z});
        if (!v) return {};
        return FixedVec3{(*v)[0], (*v)[1], (*v)[2]};
    }

    /// Preserve partial analogue input but cap diagonal motion to a unit vector.
    [[nodiscard]] constexpr FixedVec3 ClampToUnit() const noexcept
    {
        if (SquaredRaw() <= Detail::Square(kFixed16Scale)) return *this;
        // Round inward to avoid a diagonal overshoot of one raw unit.
        const auto v = *Detail::Unit(std::array{x,y,z}, false);
        return {v[0], v[1], v[2]};
    }

    /// Cross product.  Every intermediate is a 64-bit product so two
    /// near-range inputs cannot wrap.  Final result is Q16.16.
    [[nodiscard]] constexpr FixedVec3 Cross(const FixedVec3& o) const noexcept
    {
        const std::int64_t cx =
            (static_cast<std::int64_t>(y) * o.z - static_cast<std::int64_t>(z) * o.y) >> 16;
        const std::int64_t cy =
            (static_cast<std::int64_t>(z) * o.x - static_cast<std::int64_t>(x) * o.z) >> 16;
        const std::int64_t cz =
            (static_cast<std::int64_t>(x) * o.y - static_cast<std::int64_t>(y) * o.x) >> 16;
        return { Saturate(cx),
                 Saturate(cy),
                 Saturate(cz) };
    }

    // ── Comparison ────────────────────────────────────────────────────────

    [[nodiscard]] constexpr bool operator==(const FixedVec3& o) const noexcept
    {
        return x == o.x && y == o.y && z == o.z;
    }
    [[nodiscard]] constexpr bool operator!=(const FixedVec3& o) const noexcept
    {
        return !(*this == o);
    }
};

// ─── FixedQuat ──────────────────────────────────────────────────────────────

/// Q16.16 quaternion.  Same rationale as FixedVec3 — integer-only
/// multiplication so replay is bit-identical.  Stored (x, y, z, w) to
/// match `Math::Quat` byte-for-byte at the float conversion boundary.
struct FixedQuat
{
    Fixed16 x = 0;
    Fixed16 y = 0;
    Fixed16 z = 0;
    Fixed16 w = 1 << 16; ///< Identity: w = 1.0 in Q16.16.

    // ── Construction ──────────────────────────────────────────────────────

    constexpr FixedQuat() noexcept = default;
    constexpr FixedQuat(Fixed16 xf, Fixed16 yf, Fixed16 zf, Fixed16 wf) noexcept
        : x(xf), y(yf), z(zf), w(wf) {}

    [[nodiscard]] static constexpr FixedQuat Identity() noexcept
    {
        return { 0, 0, 0, 1 << 16 };
    }

    /// Construct from a float Quat — boundary-only, see FixedVec3::FromFloat.
    [[nodiscard]] static constexpr FixedQuat FromFloat(const Quat& q) noexcept
    {
        return { ToFixed16(q.x), ToFixed16(q.y), ToFixed16(q.z), ToFixed16(q.w) };
    }

    [[nodiscard]] constexpr Quat ToFloat() const noexcept
    {
        return { FromFixed16(x), FromFixed16(y), FromFixed16(z), FromFixed16(w) };
    }

    // ── Multiplication (Hamilton product) ─────────────────────────────────

    /// Hamilton product, fully integer.  Each intermediate product goes
    /// into int64 before the >>16 shift so the result stays in Q16.16
    /// range without an intermediate float.
    [[nodiscard]] constexpr FixedQuat operator*(const FixedQuat& o) const noexcept
    {
        // qx = w*o.x + x*o.w + y*o.z - z*o.y
        // qy = w*o.y - x*o.z + y*o.w + z*o.x
        // qz = w*o.z + x*o.y - y*o.x + z*o.w
        // qw = w*o.w - x*o.x - y*o.y - z*o.z
        using I64 = std::int64_t;
        return {
            Detail::SumProducts({I64(w)*o.x, I64(x)*o.w, I64(y)*o.z, -I64(z)*o.y}),
            Detail::SumProducts({I64(w)*o.y, -I64(x)*o.z, I64(y)*o.w, I64(z)*o.x}),
            Detail::SumProducts({I64(w)*o.z, I64(x)*o.y, -I64(y)*o.x, I64(z)*o.w}),
            Detail::SumProducts({I64(w)*o.w, -I64(x)*o.x, -I64(y)*o.y, -I64(z)*o.z})
        };
    }

    [[nodiscard]] constexpr std::optional<FixedQuat> Normalized() const noexcept
    {
        const auto q = Detail::Unit(std::array{x,y,z,w});
        if (!q) return {};
        return FixedQuat{(*q)[0], (*q)[1], (*q)[2], (*q)[3]};
    }

    /// Apply the normalized rotation using Q32.32 matrix coefficients.
    /// Round each final component down, with no saturated intermediate vector.
    [[nodiscard]] constexpr std::optional<FixedVec3> Rotate(FixedVec3 v) const noexcept
    {
        const auto unit = Normalized();
        if (!unit) return {};
        using I = std::int64_t;
        const I a = unit->x, b = unit->y, c = unit->z, d = unit->w;
        const auto row = [v](I i, I j, I k) {
            // Split Q32.32 coefficients into signed whole and unsigned low
            // halves before multiplying by potentially extreme Q16.16 inputs.
            const auto upper = [](I n) { return n >> 16; };
            const auto lower = [](I n) { return n & 0xffff; };
            const I high = upper(i)*v.x + upper(j)*v.y + upper(k)*v.z;
            const I low = lower(i)*v.x + lower(j)*v.y + lower(k)*v.z;
            return Saturate((high + (low >> 16)) >> 16);
        };
        constexpr I one = Fixed32::scale;
        return FixedVec3{
            row(one-2*(b*b+c*c), 2*(a*b-c*d), 2*(a*c+b*d)),
            row(2*(a*b+c*d), one-2*(a*a+c*c), 2*(b*c-a*d)),
            row(2*(a*c-b*d), 2*(b*c+a*d), one-2*(a*a+b*b))
        };
    }

    /// Conjugate: negate the vector part, keep w.  Pure integer negation.
    [[nodiscard]] constexpr FixedQuat Conjugate() const noexcept
    {
        return { Subtract(0, x), Subtract(0, y), Subtract(0, z), w };
    }
};

// ─── Boundary helpers ───────────────────────────────────────────────────────

/// Q32.32 coordinates for simulation. Convert to double only after ticking.
struct FixedPosition3
{
    Fixed32 x{}, y{}, z{};
    constexpr bool operator==(const FixedPosition3&) const noexcept = default;

    [[nodiscard]] constexpr Vec3d ToWorld() const noexcept
    {
        return {x.ToDouble(), y.ToDouble(), z.ToDouble()};
    }

    [[nodiscard]] constexpr std::optional<FixedPosition3> TryAdd(FixedPosition3 delta) const noexcept
    {
        const auto a = x.TryAdd(delta.x), b = y.TryAdd(delta.y), c = z.TryAdd(delta.z);
        if (!a || !b || !c) return {};
        return FixedPosition3{*a, *b, *c};
    }
};

/// Convert back to float Vec3.  Free function mirrors Vec3's style for
/// call-site consistency.
[[nodiscard]] inline constexpr Vec3 ToFloat(const FixedVec3& v) noexcept
{
    return v.ToFloat();
}

[[nodiscard]] inline constexpr Quat ToFloat(const FixedQuat& q) noexcept
{
    return q.ToFloat();
}

[[nodiscard]] inline constexpr FixedVec3 FromFloat(const Vec3& v) noexcept
{
    return FixedVec3::FromFloat(v);
}

[[nodiscard]] inline constexpr FixedQuat FromFloat(const Quat& q) noexcept
{
    return FixedQuat::FromFloat(q);
}

} // namespace SagaEngine::Math::Deterministic
