// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

namespace SagaEngine::UI
{
/// Border box in physical viewport pixels.
struct UiElementBounds
{
    float x = 0, y = 0, width = 0, height = 0;

    /// Diagnostic reads require the full border box, with no clipping.
    [[nodiscard]] bool FitsViewport(std::uint32_t pixelWidth, std::uint32_t pixelHeight) const noexcept
    {
        return x >= 0 && y >= 0 && width > 0 && height > 0 &&
            static_cast<double>(x) + width <= pixelWidth &&
            static_cast<double>(y) + height <= pixelHeight;
    }
};

enum class UiScaleMode : std::uint8_t
{
    Native, Fixed, MatchWidth, MatchHeight, ShortestSide, Fit
};

struct UiScalePolicy
{
    UiScaleMode mode = UiScaleMode::Native;
    std::uint32_t referenceWidth = 1920, referenceHeight = 1080;
    float minimum = 0.75f, maximum = 2.0f; // Reference modes only.
    float userScale = 1.0f;                // Applied after automatic scaling.
};

struct UiViewport
{
    std::uint32_t width = 0, height = 0; // Physical pixels, including at high DPI.
    float pixelRatio = 1.0f;             // Native pixels per window unit.
    UiScalePolicy scaling{};

    /// Physical pixels per density-independent unit. Resolution matching already
    /// uses physical pixels, so never multiply a reference scale by DPI again.
    [[nodiscard]] float Density() const noexcept
    {
        const auto valid = [](float n) { return std::isfinite(n) && n > 0; };
        const auto& p = scaling;
        float base = valid(pixelRatio) ? pixelRatio : 1.0f;
        if (p.mode == UiScaleMode::Fixed) base = 1.0f;
        else if (p.mode != UiScaleMode::Native && width && height &&
                 p.referenceWidth && p.referenceHeight && valid(p.minimum) &&
                 valid(p.maximum) && p.minimum <= p.maximum)
        {
            const float x = static_cast<float>(width) / p.referenceWidth;
            const float y = static_cast<float>(height) / p.referenceHeight;
            if (p.mode == UiScaleMode::MatchWidth) base = x;
            else if (p.mode == UiScaleMode::MatchHeight) base = y;
            else if (p.mode == UiScaleMode::ShortestSide)
                base = static_cast<float>((std::min)(width, height)) /
                    (std::min)(p.referenceWidth, p.referenceHeight);
            else base = (std::min)(x, y);
            base = std::clamp(base, p.minimum, p.maximum);
        }
        const float result = base * (valid(p.userScale) ? p.userScale : 1.0f);
        return valid(result) ? std::clamp(result, 0.125f, 16.0f) : 1.0f;
    }

    /// Symmetric inset as a fraction of each dimension, e.g. 0.05 for 5%.
    [[nodiscard]] UiElementBounds SafeBounds(float inset) const noexcept
    {
        inset = std::isfinite(inset) ? std::clamp(inset, 0.0f, 0.5f) : 0.0f;
        const float x = width * inset, y = height * inset;
        return {x, y, width - 2 * x, height - 2 * y};
    }
};

/// Map window events through the actual drawable into a physical UI viewport.
/// Normally the viewport fills the drawable. A preview may be letterboxed.
struct UiViewportMapping
{
    float left = 0, top = 0; // Destination origin in drawable pixels.
    float fit = 1;           // Drawable pixels per viewport pixel.
    float windowScaleX = 1, windowScaleY = 1;

    [[nodiscard]] static UiViewportMapping Fit(const UiViewport& viewport,
        std::uint32_t windowWidth, std::uint32_t windowHeight,
        std::uint32_t pixelWidth, std::uint32_t pixelHeight) noexcept
    {
        if (!windowWidth || !windowHeight || !pixelWidth || !pixelHeight ||
            !viewport.width || !viewport.height) return {0, 0, 0};
        const float scale = (std::min)(static_cast<float>(pixelWidth) / viewport.width,
                                       static_cast<float>(pixelHeight) / viewport.height);
        return {(pixelWidth - viewport.width * scale) * 0.5f,
                (pixelHeight - viewport.height * scale) * 0.5f, scale,
                static_cast<float>(pixelWidth) / windowWidth,
                static_cast<float>(pixelHeight) / windowHeight};
    }

    /// Keep out-of-bounds coordinates outside. Clamping would click edge widgets.
    [[nodiscard]] bool MapPointer(std::int32_t& x, std::int32_t& y) const noexcept
    {
        if (!(fit > 0)) return false;
        const double u = std::floor((static_cast<double>(x) * windowScaleX - left) / fit);
        const double v = std::floor((static_cast<double>(y) * windowScaleY - top) / fit);
        using Range = std::numeric_limits<std::int32_t>;
        const auto valid = [](double n) { return n >= (Range::min)() && n <= (Range::max)(); };
        if (!valid(u) || !valid(v)) return false;
        x = static_cast<std::int32_t>(u);
        y = static_cast<std::int32_t>(v);
        return true;
    }
};

} // namespace SagaEngine::UI
