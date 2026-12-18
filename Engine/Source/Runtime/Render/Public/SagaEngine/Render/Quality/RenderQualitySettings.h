// SPDX-License-Identifier: MPL-2.0
/// @file RenderQualitySettings.h
/// @brief Cost settings for a render backend, grouped like engine scalability
///        menus (Low / Medium / High / Ultra) and overridable value by value.
///
/// Layer  : SagaEngine / Render / Quality
/// Purpose: A RenderView says what the scene contains (lights, sky, fog).
///          These settings say how much the backend may spend drawing it.
///          A preset fills every group; callers may then change single
///          values, and the backend clamps what the device cannot do and
///          reports the result through RenderQualityReport.
///
/// Design rules:
///   - Only groups that drive real backend work live here. A group joins
///     when its feature lands, so no setting is silently ignored.
///   - A disabled group costs nothing: its pass does not run and its GPU
///     resources are released.
///   - The device's recommended preset is only a starting suggestion. The
///     caller may pick any level; only hard device limits clamp values.

#pragma once

#include "SagaEngine/Graphics/Backend/GraphicsBackend.h"

#include <algorithm>
#include <bit>
#include <cstdint>
#include <limits>

namespace SagaEngine::Render::Quality
{

using RenderQualityPreset = ::SagaEngine::Graphics::RenderQualityPreset;

/// Directional shadow map budget. The map follows the camera and covers
/// the view from the near plane out to `maxDistance` metres.
struct ShadowQuality
{
    bool enabled = true;
    std::uint32_t resolution = 2048; ///< Square map size in texels.
    float maxDistance = 45.0f;       ///< Metres of view covered.
    std::uint32_t filterRadius = 1;  ///< PCF taps per side: 1 = 3x3, 2 = 5x5.
};

/// Internal scene resolution relative to the output. Values below 1 draw
/// the scene into a smaller target and upscale it during tone mapping.
struct ResolutionQuality
{
    float renderScale = 1.0f;
};

/// Edge smoothing applied to the tone-mapped image. Only the tone-mapped
/// path smooths edges; a view without a tone mapper is drawn as is.
enum class AntiAliasingMode : std::uint8_t
{
    Off = 0,
    Smaa, ///< SMAA 1x: morphological, one frame, no motion vectors.
};

/// SMAA's own levels. Higher ones search farther along an edge, follow
/// diagonals and keep corners sharp, and cost more.
enum class SmaaPreset : std::uint8_t
{
    Low = 0,
    Medium,
    High,
    Ultra,
};

struct AntiAliasingQuality
{
    AntiAliasingMode mode = AntiAliasingMode::Smaa;
    SmaaPreset smaa = SmaaPreset::High;
};

/// Light from the sky on lit surfaces. The sky is drawn into a cube map of
/// `environmentSize` texels per face and filtered on the GPU; every lit
/// surface then reads its ambient light and its reflections from it. Zero
/// turns this off and surfaces fall back to the flat sky and ground ambient.
/// The reflection probe, when a view has one, uses the same size.
struct ReflectionQuality
{
    std::uint32_t environmentSize = 256; ///< Texels per cube face, a power of two.
    bool probe = true;                   ///< Draw the view's reflection probe.
};

struct RenderQualitySettings
{
    RenderQualityPreset preset = RenderQualityPreset::High;
    ShadowQuality shadows{};
    ResolutionQuality resolution{};
    AntiAliasingQuality antiAliasing{};
    ReflectionQuality reflections{};
};

/// Hard ranges. Values outside them are clamped, never rejected.
inline constexpr std::uint32_t kMinShadowResolution = 256;
inline constexpr std::uint32_t kMaxShadowResolution = 8192;
inline constexpr float kMinShadowDistance = 1.0f;
inline constexpr float kMaxShadowDistance = 1000.0f;
inline constexpr std::uint32_t kMaxShadowFilterRadius = 3;
inline constexpr float kMinRenderScale = 0.5f;
inline constexpr float kMaxRenderScale = 1.0f;
inline constexpr std::uint32_t kMinEnvironmentSize = 32;
inline constexpr std::uint32_t kMaxEnvironmentSize = 1024;

/// Fills every group for one level. High matches the game defaults that
/// shipped before presets existed.
[[nodiscard]] constexpr RenderQualitySettings MakeRenderQualitySettings(
    RenderQualityPreset preset) noexcept
{
    RenderQualitySettings settings{};
    settings.preset = preset;
    switch (preset)
    {
    case RenderQualityPreset::Low:
        settings.shadows.enabled = false;
        settings.shadows.resolution = 1024;
        settings.shadows.maxDistance = 30.0f;
        settings.resolution.renderScale = 0.75f;
        settings.antiAliasing.mode = AntiAliasingMode::Off;
        settings.reflections.environmentSize = 64;
        settings.reflections.probe = false;
        break;
    case RenderQualityPreset::Medium:
        settings.shadows.resolution = 1024;
        settings.shadows.maxDistance = 30.0f;
        settings.antiAliasing.smaa = SmaaPreset::Medium;
        settings.reflections.environmentSize = 128;
        break;
    case RenderQualityPreset::High:
        break;
    case RenderQualityPreset::Ultra:
        settings.shadows.resolution = 4096;
        settings.shadows.maxDistance = 60.0f;
        settings.shadows.filterRadius = 2;
        settings.antiAliasing.smaa = SmaaPreset::Ultra;
        settings.reflections.environmentSize = 512;
        break;
    }
    return settings;
}

/// Coarse device class used to suggest a starting preset.
enum class RenderAdapterClass : std::uint8_t
{
    Unknown = 0,
    Software,
    Integrated,
    Discrete,
};

[[nodiscard]] constexpr RenderQualityPreset RecommendRenderQualityPreset(
    RenderAdapterClass adapter) noexcept
{
    switch (adapter)
    {
    case RenderAdapterClass::Discrete:
        return RenderQualityPreset::Ultra;
    case RenderAdapterClass::Integrated:
        return RenderQualityPreset::Medium;
    case RenderAdapterClass::Software:
    case RenderAdapterClass::Unknown:
        break;
    }
    return RenderQualityPreset::Low;
}

/// Device limits that clamp requested values.
struct RenderQualityLimits
{
    std::uint32_t maxTexture2DSize = std::numeric_limits<std::uint32_t>::max();
};

/// Bit flags naming each value the backend had to change.
enum RenderQualityAdjustment : std::uint32_t
{
    kRenderQualityUnchanged = 0,
    kShadowResolutionClamped = 1u << 0,
    kShadowDistanceClamped = 1u << 1,
    kShadowFilterClamped = 1u << 2,
    kRenderScaleClamped = 1u << 3,
    kShadowResolutionAboveDeviceMax = 1u << 4,
    kAntiAliasingClamped = 1u << 5,
    kReflectionClamped = 1u << 6,
};

/// What the backend was asked for, what it uses, and why they differ.
struct RenderQualityReport
{
    bool supported = false; ///< False: backend ignores quality.
    RenderQualitySettings requested{};
    RenderQualitySettings applied{};
    RenderQualityPreset recommended = RenderQualityPreset::Low;
    RenderAdapterClass adapter = RenderAdapterClass::Unknown;
    std::uint32_t adjustments = kRenderQualityUnchanged;
};

/// Clamps every value into its hard range and the device limits.
/// Returns the usable settings and ORs the reasons into `adjustments`.
[[nodiscard]] constexpr RenderQualitySettings ClampRenderQualitySettings(
    const RenderQualitySettings& requested,
    const RenderQualityLimits& limits,
    std::uint32_t& adjustments) noexcept
{
    RenderQualitySettings out = requested;

    auto& shadows = out.shadows;
    const std::uint32_t resolution = std::clamp(shadows.resolution,
                                                kMinShadowResolution,
                                                kMaxShadowResolution);
    if (resolution != shadows.resolution)
        adjustments |= kShadowResolutionClamped;
    shadows.resolution = resolution;
    if (shadows.resolution > limits.maxTexture2DSize)
    {
        shadows.resolution = std::max(limits.maxTexture2DSize, kMinShadowResolution);
        adjustments |= kShadowResolutionAboveDeviceMax;
    }

    // NaN fails both comparisons, so it lands on the minimum.
    const float distance = shadows.maxDistance >= kMinShadowDistance
                               ? std::min(shadows.maxDistance, kMaxShadowDistance)
                               : kMinShadowDistance;
    if (distance != shadows.maxDistance)
        adjustments |= kShadowDistanceClamped;
    shadows.maxDistance = distance;

    if (shadows.filterRadius > kMaxShadowFilterRadius)
    {
        shadows.filterRadius = kMaxShadowFilterRadius;
        adjustments |= kShadowFilterClamped;
    }

    auto& scale = out.resolution.renderScale;
    const float clampedScale = scale >= kMinRenderScale ? std::min(scale, kMaxRenderScale)
                                                        : kMinRenderScale;
    if (clampedScale != scale)
        adjustments |= kRenderScaleClamped;
    scale = clampedScale;

    // A value no enumerator names falls back to the nearest known one.
    auto& aa = out.antiAliasing;
    if (aa.mode > AntiAliasingMode::Smaa)
    {
        aa.mode = AntiAliasingMode::Off;
        adjustments |= kAntiAliasingClamped;
    }
    if (aa.smaa > SmaaPreset::Ultra)
    {
        aa.smaa = SmaaPreset::Ultra;
        adjustments |= kAntiAliasingClamped;
    }

    // Zero stays off. Any other size becomes a power of two in range that
    // the device can hold, rounding down.
    auto& size = out.reflections.environmentSize;
    if (size != 0u)
    {
        const std::uint32_t deviceMax =
            std::bit_floor(std::max(limits.maxTexture2DSize, kMinEnvironmentSize));
        const std::uint32_t clampedSize = std::min(
            std::bit_floor(std::clamp(size, kMinEnvironmentSize, kMaxEnvironmentSize)),
            deviceMax);
        if (clampedSize != size)
            adjustments |= kReflectionClamped;
        size = clampedSize;
    }
    return out;
}

} // namespace SagaEngine::Render::Quality
