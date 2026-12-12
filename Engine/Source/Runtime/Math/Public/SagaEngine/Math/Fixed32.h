// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Math/DeterministicMath.h"
#include <compare>

namespace SagaEngine::Math::Deterministic
{
// Unsigned magnitude avoids negating INT_MIN in the signed domain.
namespace Detail
{
using U64 = std::uint64_t;
using I64 = std::int64_t;
constexpr U64 Magnitude(I64 x) noexcept
{
    return x < 0 ? U64{0} - static_cast<U64>(x) : static_cast<U64>(x);
}

struct Product { U64 hi, lo; };

/// Portable 64x64 product, including compilers without a native 128-bit type.
constexpr Product FullProduct(U64 a, U64 b) noexcept
{
    const U64 al = std::uint32_t(a), ah = a >> 32;
    const U64 bl = std::uint32_t(b), bh = b >> 32;
    const U64 low = al * bl;
    const U64 middle = ah * bl + (low >> 32);
    const U64 carry = al * bh + std::uint32_t(middle);
    return {ah * bh + (middle >> 32) + (carry >> 32),
            (carry << 32) | std::uint32_t(low)};
}

constexpr U64 IntegerRoot(U64 value) noexcept
{
    U64 root = 0;
    for (U64 bit = U64{1} << 62; bit; bit >>= 2)
    {
        if (value >= root + bit)
        {
            value -= root + bit;
            root = (root >> 1) + bit;
        }
        else root >>= 1;
    }
    return root;
}
} // namespace Detail

/// Non-negative Q16.16 square root, rounded down by less than one raw unit.
[[nodiscard]] constexpr std::optional<Fixed16> SqrtFixed16(Fixed16 value) noexcept
{
    if (value < 0) return {};
    return static_cast<Fixed16>(Detail::IntegerRoot(std::uint64_t(value) << 16));
}

/// Signed Q32.32. Construction from raw bits is explicit at the call site.
/// +, - and * saturate. Like Q16.16, products round down and quotients
/// truncate toward zero. Try operations reject unrepresentable results.
struct Fixed32
{
    std::int64_t raw{};
    static constexpr std::int64_t scale = std::int64_t{1} << 32;
    static constexpr auto low = std::numeric_limits<std::int64_t>::min();
    static constexpr auto high = std::numeric_limits<std::int64_t>::max();

    [[nodiscard]] static constexpr Fixed32 FromInt(std::int32_t value) noexcept
    {
        return {value * scale};
    }
    [[nodiscard]] static constexpr Fixed32 FromFixed16(Fixed16 value) noexcept
    {
        return {std::int64_t(value) * kFixed16Scale};
    }
    [[nodiscard]] constexpr Fixed16 ToFixed16() const noexcept
    {
        return Saturate(raw / kFixed16Scale);
    }
    /// For rendering and diagnostics. Large values may lose fractional bits.
    [[nodiscard]] constexpr double ToDouble() const noexcept { return double(raw) / scale; }

    constexpr auto operator<=>(const Fixed32&) const noexcept = default;

    [[nodiscard]] constexpr std::optional<Fixed32> TryAdd(Fixed32 b) const noexcept
    {
        if ((b.raw > 0 && raw > high - b.raw) || (b.raw < 0 && raw < low - b.raw)) return {};
        return Fixed32{raw + b.raw};
    }
    [[nodiscard]] constexpr std::optional<Fixed32> TrySubtract(Fixed32 b) const noexcept
    {
        if ((b.raw > 0 && raw < low + b.raw) || (b.raw < 0 && raw > high + b.raw)) return {};
        return Fixed32{raw - b.raw};
    }
    [[nodiscard]] constexpr std::optional<Fixed32> TryMultiply(Fixed32 b) const noexcept
    {
        const bool negative = (raw < 0) != (b.raw < 0);
        const auto [hi, lo] = Detail::FullProduct(Detail::Magnitude(raw), Detail::Magnitude(b.raw));
        if (hi >> 32) return {};
        auto magnitude = (hi << 32) | (lo >> 32);
        if (negative && std::uint32_t(lo) != 0)
        {
            if (magnitude >= Detail::Magnitude(low)) return {};
            ++magnitude;
        }
        return Signed(magnitude, negative);
    }

    [[nodiscard]] constexpr Fixed32 operator+(Fixed32 b) const noexcept
    {
        return TryAdd(b).value_or(Fixed32{b.raw < 0 ? low : high});
    }
    [[nodiscard]] constexpr Fixed32 operator-(Fixed32 b) const noexcept
    {
        return TrySubtract(b).value_or(Fixed32{b.raw > 0 ? low : high});
    }
    [[nodiscard]] constexpr Fixed32 operator*(Fixed32 b) const noexcept
    {
        return TryMultiply(b).value_or(Fixed32{(raw < 0) != (b.raw < 0) ? low : high});
    }

    /// Exact 96-by-64 long division of (abs(numerator) << 32). Remainder
    /// stays below |denominator| <= 2^63, so shifting it left once is safe.
    [[nodiscard]] static constexpr std::optional<Fixed32> FromRatio(
        std::int64_t numerator, std::int64_t denominator) noexcept
    {
        const auto a = Detail::Magnitude(numerator), b = Detail::Magnitude(denominator);
        auto remainder = a >> 32;
        if (remainder >= b) return {}; // Includes division by zero.
        auto bits = a << 32;
        for (int i = 0; i < 64; ++i)
        {
            remainder = (remainder << 1) | (bits >> 63);
            bits <<= 1;
            if (remainder >= b) { remainder -= b; bits |= 1; }
        }
        return Signed(bits, (numerator < 0) != (denominator < 0));
    }

    [[nodiscard]] constexpr std::optional<Fixed32> TryDivide(Fixed32 b) const noexcept
    {
        return FromRatio(raw, b.raw);
    }

    [[nodiscard]] constexpr std::optional<Fixed32> Sqrt() const noexcept
    {
        if (raw < 0) return {};
        const auto hi = std::uint64_t(raw) >> 32, lo = std::uint64_t(raw) << 32;
        std::uint64_t root = 0;
        for (auto bit = std::uint64_t{1} << 47; bit; bit >>= 1)
        {
            const auto square = Detail::FullProduct(root | bit, root | bit);
            if (square.hi < hi || (square.hi == hi && square.lo <= lo)) root |= bit;
        }
        return Fixed32{static_cast<std::int64_t>(root)};
    }

private:
    static constexpr std::optional<Fixed32> Signed(std::uint64_t magnitude, bool negative) noexcept
    {
        if (negative && magnitude == Detail::Magnitude(low)) return Fixed32{low};
        if (magnitude > std::uint64_t(high)) return {};
        const auto value = static_cast<std::int64_t>(magnitude);
        return Fixed32{negative ? -value : value};
    }
};
} // namespace SagaEngine::Math::Deterministic
