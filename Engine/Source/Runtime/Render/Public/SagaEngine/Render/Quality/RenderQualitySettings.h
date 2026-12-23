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

/// Directional shadow budget. The maps follow the camera and cover the view
/// from the near plane out to `maxDistance` metres, split into `cascades`
/// slices that grow with distance, each with its own map.
struct ShadowQuality
{
    bool enabled = true;
    std::uint32_t resolution = 2048; ///< Square size of each cascade's map in texels.
    float maxDistance = 45.0f;       ///< Metres of view covered.
    std::uint32_t filterRadius = 1;  ///< PCF taps per side: 1 = 3x3, 2 = 5x5.
    std::uint32_t cascades = 3;      ///< Slices of the view, 1 to 4.
};

/// Shadows of the local lights that cast them. Each spot light takes one
/// layer of the map and each point light six, one a side; the lights
/// nearest the camera that the view can see get layers first.
/// With `reuse`, a layer whose light, casters and their places are just as
/// they were the frame before is kept as it was drawn then; turned off,
/// every layer is drawn again each frame, which is useful to compare. With
/// `scaleWithDistance`, a light whose reach covers less than the view's
/// height draws its layers at half their size, and one under half the
/// view's height at a quarter.
struct LocalShadowQuality
{
    bool enabled = true;
    std::uint32_t resolution = 1024; ///< Square size of each layer in texels.
    std::uint32_t layers = 24;       ///< Layers of the map, 6 to 36.
    bool reuse = true;
    bool scaleWithDistance = true;
};

/// Indirect light from the view's irradiance volume. `probes` is how many
/// probes run along the box's longest side; the other sides get as many as
/// keep them about as far apart, two at least. `probesPerFrame` of them are
/// drawn again each frame while the volume is being redrawn.
struct IndirectLightQuality
{
    bool enabled = true;
    std::uint32_t probes = 12;
    std::uint32_t probesPerFrame = 16;
};

/// Internal scene resolution relative to the output. Values below 1 draw
/// the scene into a smaller target and upscale it during tone mapping.
struct ResolutionQuality
{
    float renderScale = 1.0f;
};

/// Edge smoothing. Only the tone-mapped path smooths edges; a view without a
/// tone mapper is drawn as is.
enum class AntiAliasingMode : std::uint8_t
{
    Off = 0,
    Smaa, ///< SMAA 1x on the tone-mapped image: morphological, one frame.
    /// Temporal: the camera shifts by less than a pixel each frame and the
    /// frames are blended along the scene's motion, before tone mapping.
    Taa,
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
    AntiAliasingMode mode = AntiAliasingMode::Taa;
    SmaaPreset smaa = SmaaPreset::High; ///< Used when `mode` is Smaa.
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

/// XeGTAO's own levels: how many directions and steps each pixel searches.
enum class AmbientOcclusionLevel : std::uint8_t
{
    Low = 0,
    Medium,
    High,
    Ultra,
};

/// Ambient light that nearby geometry blocks. GTAO reads the scene depth
/// and finds how much of the sky above each pixel lies behind surfaces
/// within `radius` metres. It darkens only the light from the sky and the
/// reflections; the sun and local lights keep their full strength.
struct AmbientOcclusionQuality
{
    bool enabled = true;
    bool halfResolution = false; ///< Search at half the scene's size in each direction.
    AmbientOcclusionLevel level = AmbientOcclusionLevel::Medium;
    std::uint32_t denoisePasses = 2; ///< Edge-aware blurs after the search, 1 to 3.
    float radius = 0.5f;             ///< Metres around each pixel that can block light.
};

/// Light that spills from bright areas into their surroundings. The scene is
/// halved `levels` times and blurred back up; how strongly it shows is the
/// view's PostProcessData::bloomIntensity. Like anti-aliasing it applies
/// only when a tone mapper is set.
struct BloomQuality
{
    bool enabled = true;
    std::uint32_t levels = 6; ///< Halvings, from half the scene's size down; 1 to 8.
};

/// Depth of field for views that ask for it. The blur is gathered at half
/// the scene's size in each direction when `halfResolution` is set, from
/// `samples` taps on a disc, and reaches at most `maxBlur` of the scene's
/// width from a pixel. Like bloom it applies only with a tone mapper.
struct DepthOfFieldQuality
{
    bool enabled = true;
    bool halfResolution = true;
    std::uint32_t samples = 32; ///< 8 to 96.
    float maxBlur = 0.02f;      ///< Share of the width, 0.005 to 0.05.
};

/// Motion blur for views that ask for it. Each pixel gathers `samples`
/// taps along the fastest motion around it, and a pixel's blur reaches at
/// most `maxBlur` of the scene's width to either side. Like bloom it
/// applies only with a tone mapper.
struct MotionBlurQuality
{
    bool enabled = true;
    std::uint32_t samples = 12; ///< 4 to 32.
    float maxBlur = 0.03f;      ///< Share of the width, 0.005 to 0.05.
};

/// Reflections traced through the scene's depth, so smooth surfaces show
/// what is on screen and not only the sky and the reflection probe. Rough
/// surfaces fall back to those. Like ambient occlusion it applies only when
/// a tone mapper is set.
struct ScreenSpaceReflectionQuality
{
    bool enabled = true;
    bool halfResolution = false; ///< Trace at half the scene's size in each direction.
    std::uint32_t steps = 48;    ///< Most steps a ray takes through the depth; 8 to 128.
};

/// Short shadows of the sun traced through the scene's depth, so small
/// gaps the shadow map is too coarse for, such as where an object stands
/// on the ground, stay dark. Each pixel walks 0.3 m towards the sun. Like
/// ambient occlusion it applies only when a tone mapper is set, and only
/// while the sun casts shadows.
struct ContactShadowQuality
{
    bool enabled = true;
    bool halfResolution = false; ///< Trace at half the scene's size in each direction.
    std::uint32_t steps = 16;    ///< Steps along each ray; 4 to 64.
};

/// Fog lit in a grid of cells that follows the view out to 100 m, so the
/// sun's shadow carves shafts of light through it and glass is fogged like
/// everything else. The view's FogData sets how thick it is. Without it, or
/// on Low, the fog is the height fog worked out per pixel. Like ambient
/// occlusion it applies only when a tone mapper is set.
struct VolumetricFogQuality
{
    bool enabled = true;
    std::uint32_t width = 160; ///< Cells across the view; 16 to 256.
    std::uint32_t height = 90; ///< Cells up the view; 9 to 256.
    std::uint32_t slices = 64; ///< Cells into the view; 16 to 256.
};

/// How far each mesh keeps its finer levels of detail. A mesh's own LOD
/// distances are multiplied by `lodDistanceScale`, so a larger value keeps
/// detail further out; 0.25 to 4. With `instancing`, draws of the same level
/// of the same mesh share one draw call where the result stays the same;
/// turned off, every draw is a call of its own, which is useful to compare.
struct GeometryQuality
{
    float lodDistanceScale = 1.0f;
    bool instancing = true;
};

/// GPU particles: on or off, and the most particles of all the view's
/// emitters alive at once (1024 to 262144). The emitters nearest the camera
/// keep their particles first; one past the budget is drawn with what is
/// left, or not at all.
struct ParticleQuality
{
    bool enabled = true;
    std::uint32_t budget = 65536;
};

/// Decals: on or off, the most a view draws (1 to 128; those nearest the
/// camera are kept), and the size their pictures are kept at on the GPU
/// (128 to 1024 texels square, rounded down to a power of two). Up to 16
/// pictures are kept at once.
struct DecalQuality
{
    bool enabled = true;
    std::uint32_t maxDecals = 128;
    std::uint32_t textureSize = 512;
};

struct RenderQualitySettings
{
    RenderQualityPreset preset = RenderQualityPreset::High;
    ShadowQuality shadows{};
    LocalShadowQuality localShadows{};
    IndirectLightQuality indirectLight{};
    ResolutionQuality resolution{};
    AntiAliasingQuality antiAliasing{};
    ReflectionQuality reflections{};
    AmbientOcclusionQuality ambientOcclusion{};
    BloomQuality bloom{};
    DepthOfFieldQuality depthOfField{};
    MotionBlurQuality motionBlur{};
    ScreenSpaceReflectionQuality screenSpaceReflections{};
    ContactShadowQuality contactShadows{};
    VolumetricFogQuality volumetricFog{};
    GeometryQuality geometry{};
    ParticleQuality particles{};
    DecalQuality decals{};
};

/// Hard ranges. Values outside them are clamped, never rejected.
inline constexpr std::uint32_t kMinShadowResolution = 256;
inline constexpr std::uint32_t kMaxShadowResolution = 8192;
inline constexpr float kMinShadowDistance = 1.0f;
inline constexpr float kMaxShadowDistance = 1000.0f;
inline constexpr std::uint32_t kMaxShadowFilterRadius = 3;
inline constexpr std::uint32_t kMinShadowCascades = 1;
inline constexpr std::uint32_t kMaxShadowCascades = 4;
/// Most memory the cascades of the shadow map may take together: one 8192
/// map, or four 4096 ones. Each texel is a 32-bit depth.
inline constexpr std::uint64_t kMaxShadowMapBytes = 256ull * 1024ull * 1024ull;
inline constexpr std::uint64_t kShadowMapBytesPerTexel = 4ull;
inline constexpr std::uint32_t kMinLocalShadowResolution = 256;
inline constexpr std::uint32_t kMaxLocalShadowResolution = 2048;
/// One point light's six sides, up to six point lights.
inline constexpr std::uint32_t kMinLocalShadowLayers = 6;
inline constexpr std::uint32_t kMaxLocalShadowLayers = 36;
/// Most memory the local shadow map may take.
inline constexpr std::uint64_t kMaxLocalShadowMapBytes = 256ull * 1024ull * 1024ull;
inline constexpr std::uint32_t kMinIrradianceProbes = 2;
inline constexpr std::uint32_t kMaxIrradianceProbes = 32;
inline constexpr std::uint32_t kMinIrradianceProbesPerFrame = 1;
inline constexpr std::uint32_t kMaxIrradianceProbesPerFrame = 64;
inline constexpr std::uint32_t kMinDepthOfFieldSamples = 8;
inline constexpr std::uint32_t kMaxDepthOfFieldSamples = 96;
inline constexpr float kMinDepthOfFieldBlur = 0.005f;
inline constexpr float kMaxDepthOfFieldBlur = 0.05f;
inline constexpr std::uint32_t kMinMotionBlurSamples = 4;
inline constexpr std::uint32_t kMaxMotionBlurSamples = 32;
inline constexpr float kMinMotionBlurLength = 0.005f;
inline constexpr float kMaxMotionBlurLength = 0.05f;
inline constexpr float kMinRenderScale = 0.5f;
inline constexpr float kMaxRenderScale = 1.0f;
inline constexpr std::uint32_t kMinEnvironmentSize = 32;
inline constexpr std::uint32_t kMaxEnvironmentSize = 1024;
inline constexpr std::uint32_t kMinAmbientOcclusionDenoisePasses = 1;
inline constexpr std::uint32_t kMaxAmbientOcclusionDenoisePasses = 3;
inline constexpr float kMinAmbientOcclusionRadius = 0.05f;
inline constexpr float kMaxAmbientOcclusionRadius = 5.0f;
inline constexpr std::uint32_t kMinBloomLevels = 1;
inline constexpr std::uint32_t kMaxBloomLevels = 8;
inline constexpr std::uint32_t kMinScreenSpaceReflectionSteps = 8;
inline constexpr std::uint32_t kMaxScreenSpaceReflectionSteps = 128;
inline constexpr std::uint32_t kMinContactShadowSteps = 4;
inline constexpr std::uint32_t kMaxContactShadowSteps = 64;
inline constexpr std::uint32_t kMinVolumetricFogWidth = 16;
inline constexpr std::uint32_t kMinVolumetricFogHeight = 9;
inline constexpr std::uint32_t kMinVolumetricFogSlices = 16;
inline constexpr std::uint32_t kMaxVolumetricFogCells = 256;
inline constexpr float kMinLodDistanceScale = 0.25f;
inline constexpr float kMaxLodDistanceScale = 4.0f;
inline constexpr std::uint32_t kMinParticleBudget = 1024;
inline constexpr std::uint32_t kMaxParticleBudget = 262144;
inline constexpr std::uint32_t kMaxDecals = 128;
inline constexpr std::uint32_t kMinDecalTextureSize = 128;
inline constexpr std::uint32_t kMaxDecalTextureSize = 1024;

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
        settings.shadows.cascades = 2;
        settings.localShadows.enabled = false;
        settings.localShadows.resolution = 512;
        settings.localShadows.layers = 6;
        settings.indirectLight.enabled = false;
        settings.indirectLight.probes = 6;
        settings.indirectLight.probesPerFrame = 4;
        settings.depthOfField.enabled = false;
        settings.depthOfField.samples = 16;
        settings.motionBlur.enabled = false;
        settings.motionBlur.samples = 8;
        settings.resolution.renderScale = 0.75f;
        settings.antiAliasing.mode = AntiAliasingMode::Off;
        settings.reflections.environmentSize = 64;
        settings.reflections.probe = false;
        settings.ambientOcclusion.enabled = false;
        settings.ambientOcclusion.halfResolution = true;
        settings.ambientOcclusion.level = AmbientOcclusionLevel::Low;
        settings.bloom.enabled = false;
        settings.bloom.levels = 4;
        settings.screenSpaceReflections.enabled = false;
        settings.screenSpaceReflections.halfResolution = true;
        settings.screenSpaceReflections.steps = 32;
        settings.contactShadows.enabled = false;
        settings.contactShadows.halfResolution = true;
        settings.contactShadows.steps = 8;
        settings.volumetricFog.enabled = false;
        settings.volumetricFog.width = 80;
        settings.volumetricFog.height = 45;
        settings.volumetricFog.slices = 32;
        settings.geometry.lodDistanceScale = 0.5f;
        settings.particles.budget = 16384;
        settings.decals.maxDecals = 32;
        settings.decals.textureSize = 256;
        break;
    case RenderQualityPreset::Medium:
        settings.shadows.resolution = 1024;
        settings.shadows.maxDistance = 30.0f;
        settings.shadows.cascades = 2;
        settings.localShadows.resolution = 512;
        settings.localShadows.layers = 12;
        settings.indirectLight.probes = 8;
        settings.indirectLight.probesPerFrame = 8;
        settings.depthOfField.samples = 16;
        settings.motionBlur.samples = 8;
        settings.antiAliasing.mode = AntiAliasingMode::Smaa;
        settings.antiAliasing.smaa = SmaaPreset::Medium;
        settings.reflections.environmentSize = 128;
        settings.ambientOcclusion.halfResolution = true;
        settings.ambientOcclusion.level = AmbientOcclusionLevel::Low;
        settings.bloom.levels = 4;
        settings.screenSpaceReflections.halfResolution = true;
        settings.screenSpaceReflections.steps = 32;
        settings.contactShadows.halfResolution = true;
        settings.contactShadows.steps = 8;
        settings.volumetricFog.width = 80;
        settings.volumetricFog.height = 45;
        settings.volumetricFog.slices = 32;
        settings.geometry.lodDistanceScale = 0.75f;
        settings.particles.budget = 32768;
        settings.decals.maxDecals = 64;
        break;
    case RenderQualityPreset::High:
        break;
    case RenderQualityPreset::Ultra:
        settings.shadows.maxDistance = 60.0f;
        settings.shadows.filterRadius = 2;
        settings.shadows.cascades = 4;
        settings.localShadows.layers = 36;
        settings.indirectLight.probes = 16;
        settings.indirectLight.probesPerFrame = 32;
        settings.depthOfField.halfResolution = false;
        settings.depthOfField.samples = 48;
        settings.motionBlur.samples = 16;
        settings.antiAliasing.smaa = SmaaPreset::Ultra;
        settings.reflections.environmentSize = 512;
        settings.ambientOcclusion.level = AmbientOcclusionLevel::High;
        settings.ambientOcclusion.denoisePasses = 3;
        settings.screenSpaceReflections.steps = 64;
        settings.contactShadows.steps = 24;
        settings.volumetricFog.slices = 128;
        settings.geometry.lodDistanceScale = 1.5f;
        settings.particles.budget = 131072;
        settings.decals.textureSize = 1024;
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
    kShadowCascadesClamped = 1u << 7,
    kShadowMemoryBudgetClamped = 1u << 8,
    kAmbientOcclusionClamped = 1u << 9,
    kBloomClamped = 1u << 10,
    kScreenSpaceReflectionClamped = 1u << 11,
    kContactShadowClamped = 1u << 12,
    kVolumetricFogClamped = 1u << 13,
    kLocalShadowClamped = 1u << 14,
    kIndirectLightClamped = 1u << 15,
    kDepthOfFieldClamped = 1u << 16,
    kMotionBlurClamped = 1u << 17,
    kGeometryClamped = 1u << 18,
    kParticlesClamped = 1u << 19,
    kDecalsClamped = 1u << 20,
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

/// Largest square side whose `layers` layers fit `bytes` of 32-bit depth.
[[nodiscard]] constexpr std::uint32_t MaxShadowSideForLayers(std::uint64_t bytes,
                                                             std::uint32_t layers) noexcept
{
    const std::uint64_t texels = bytes /
                                 (kShadowMapBytesPerTexel * std::max<std::uint64_t>(layers, 1u));
    std::uint64_t side = 0;
    for (std::uint64_t step = std::uint64_t{1} << 31u; step != 0u; step >>= 1u)
    {
        if ((side + step) * (side + step) <= texels)
            side += step;
    }
    return static_cast<std::uint32_t>(side);
}

/// Largest map side whose `cascades` layers fit kMaxShadowMapBytes.
[[nodiscard]] constexpr std::uint32_t MaxShadowResolutionForCascades(
    std::uint32_t cascades) noexcept
{
    return MaxShadowSideForLayers(kMaxShadowMapBytes, cascades);
}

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

    const std::uint32_t cascades =
        std::clamp(shadows.cascades, kMinShadowCascades, kMaxShadowCascades);
    if (cascades != shadows.cascades)
        adjustments |= kShadowCascadesClamped;
    shadows.cascades = cascades;

    // Every cascade has a layer of its own, so more cascades leave less
    // room for each.
    const std::uint32_t budgetResolution = MaxShadowResolutionForCascades(shadows.cascades);
    if (shadows.resolution > budgetResolution)
    {
        shadows.resolution = budgetResolution;
        adjustments |= kShadowMemoryBudgetClamped;
    }

    auto& local = out.localShadows;
    const std::uint32_t localResolution = std::clamp(local.resolution,
                                                     kMinLocalShadowResolution,
                                                     kMaxLocalShadowResolution);
    const std::uint32_t localLayers = std::clamp(local.layers,
                                                 kMinLocalShadowLayers,
                                                 kMaxLocalShadowLayers);
    if (localResolution != local.resolution || localLayers != local.layers)
        adjustments |= kLocalShadowClamped;
    local.resolution = localResolution;
    local.layers = localLayers;
    const std::uint32_t localMax = std::min(
        MaxShadowSideForLayers(kMaxLocalShadowMapBytes, local.layers), limits.maxTexture2DSize);
    if (local.resolution > localMax)
    {
        local.resolution = std::max(localMax, kMinLocalShadowResolution);
        adjustments |= kLocalShadowClamped;
    }

    auto& indirect = out.indirectLight;
    const std::uint32_t probes = std::clamp(indirect.probes,
                                            kMinIrradianceProbes,
                                            kMaxIrradianceProbes);
    const std::uint32_t probesPerFrame = std::clamp(indirect.probesPerFrame,
                                                    kMinIrradianceProbesPerFrame,
                                                    kMaxIrradianceProbesPerFrame);
    if (probes != indirect.probes || probesPerFrame != indirect.probesPerFrame)
        adjustments |= kIndirectLightClamped;
    indirect.probes = probes;
    indirect.probesPerFrame = probesPerFrame;

    auto& dof = out.depthOfField;
    const std::uint32_t dofSamples = std::clamp(dof.samples,
                                                kMinDepthOfFieldSamples,
                                                kMaxDepthOfFieldSamples);
    // NaN fails both comparisons, so it lands on the minimum.
    const float maxBlur = dof.maxBlur >= kMinDepthOfFieldBlur
                              ? std::min(dof.maxBlur, kMaxDepthOfFieldBlur)
                              : kMinDepthOfFieldBlur;
    if (dofSamples != dof.samples || maxBlur != dof.maxBlur)
        adjustments |= kDepthOfFieldClamped;
    dof.samples = dofSamples;
    dof.maxBlur = maxBlur;

    auto& motion = out.motionBlur;
    const std::uint32_t motionSamples = std::clamp(motion.samples,
                                                   kMinMotionBlurSamples,
                                                   kMaxMotionBlurSamples);
    const float motionLength = motion.maxBlur >= kMinMotionBlurLength
                                   ? std::min(motion.maxBlur, kMaxMotionBlurLength)
                                   : kMinMotionBlurLength;
    if (motionSamples != motion.samples || motionLength != motion.maxBlur)
        adjustments |= kMotionBlurClamped;
    motion.samples = motionSamples;
    motion.maxBlur = motionLength;

    auto& scale = out.resolution.renderScale;
    const float clampedScale = scale >= kMinRenderScale ? std::min(scale, kMaxRenderScale)
                                                        : kMinRenderScale;
    if (clampedScale != scale)
        adjustments |= kRenderScaleClamped;
    scale = clampedScale;

    // A value no enumerator names falls back to the nearest known one.
    auto& aa = out.antiAliasing;
    if (aa.mode > AntiAliasingMode::Taa)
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

    auto& ao = out.ambientOcclusion;
    if (ao.level > AmbientOcclusionLevel::Ultra)
    {
        ao.level = AmbientOcclusionLevel::Ultra;
        adjustments |= kAmbientOcclusionClamped;
    }
    const std::uint32_t passes = std::clamp(
        ao.denoisePasses, kMinAmbientOcclusionDenoisePasses, kMaxAmbientOcclusionDenoisePasses);
    const float radius = ao.radius >= kMinAmbientOcclusionRadius
                             ? std::min(ao.radius, kMaxAmbientOcclusionRadius)
                             : kMinAmbientOcclusionRadius;
    if (passes != ao.denoisePasses || radius != ao.radius)
        adjustments |= kAmbientOcclusionClamped;
    ao.denoisePasses = passes;
    ao.radius = radius;

    auto& levels = out.bloom.levels;
    const std::uint32_t clampedLevels = std::clamp(levels, kMinBloomLevels, kMaxBloomLevels);
    if (clampedLevels != levels)
        adjustments |= kBloomClamped;
    levels = clampedLevels;

    auto& steps = out.screenSpaceReflections.steps;
    const std::uint32_t clampedSteps =
        std::clamp(steps, kMinScreenSpaceReflectionSteps, kMaxScreenSpaceReflectionSteps);
    if (clampedSteps != steps)
        adjustments |= kScreenSpaceReflectionClamped;
    steps = clampedSteps;

    auto& contactSteps = out.contactShadows.steps;
    const std::uint32_t clampedContactSteps = std::clamp(contactSteps,
                                                         kMinContactShadowSteps,
                                                         kMaxContactShadowSteps);
    if (clampedContactSteps != contactSteps)
        adjustments |= kContactShadowClamped;
    contactSteps = clampedContactSteps;

    auto& fog = out.volumetricFog;
    const auto cells = [&](std::uint32_t& value, std::uint32_t lowest) {
        const std::uint32_t clamped = std::clamp(value, lowest, kMaxVolumetricFogCells);
        if (clamped != value)
            adjustments |= kVolumetricFogClamped;
        value = clamped;
    };
    cells(fog.width, kMinVolumetricFogWidth);
    cells(fog.height, kMinVolumetricFogHeight);
    cells(fog.slices, kMinVolumetricFogSlices);

    // NaN goes to the default, which the comparisons below would keep.
    auto& lodScale = out.geometry.lodDistanceScale;
    const float clampedLodScale = lodScale == lodScale ? std::clamp(lodScale,
                                                                    kMinLodDistanceScale,
                                                                    kMaxLodDistanceScale)
                                                       : 1.0f;
    if (clampedLodScale != lodScale)
        adjustments |= kGeometryClamped;
    lodScale = clampedLodScale;

    auto& particleBudget = out.particles.budget;
    const std::uint32_t clampedBudget = std::clamp(particleBudget,
                                                   kMinParticleBudget,
                                                   kMaxParticleBudget);
    if (clampedBudget != particleBudget)
        adjustments |= kParticlesClamped;
    particleBudget = clampedBudget;

    auto& decals = out.decals;
    const std::uint32_t maxDecals = std::clamp(decals.maxDecals, 1u, kMaxDecals);
    std::uint32_t decalSize = kMinDecalTextureSize;
    while (decalSize * 2u <= std::min(decals.textureSize, kMaxDecalTextureSize))
        decalSize *= 2u;
    if (maxDecals != decals.maxDecals || decalSize != decals.textureSize)
        adjustments |= kDecalsClamped;
    decals.maxDecals = maxDecals;
    decals.textureSize = decalSize;
    return out;
}

} // namespace SagaEngine::Render::Quality
