// SPDX-License-Identifier: MPL-2.0
/// @file RenderQualitySettingsTests.cpp
/// @brief Quality presets, device recommendation and value clamping.

#include "SagaEngine/Render/Backend/IRenderBackend.h"
#include "SagaEngine/Render/Quality/RenderQualitySettings.h"

#include <gtest/gtest.h>

#include <array>
#include <limits>
#include <utility>

namespace Quality = SagaEngine::Render::Quality;
using Quality::RenderQualityPreset;

namespace
{

constexpr std::array kPresets{
    RenderQualityPreset::Low,
    RenderQualityPreset::Medium,
    RenderQualityPreset::High,
    RenderQualityPreset::Ultra,
};

} // namespace

TEST(RenderQualitySettings, EachPresetNamesItselfAndIsAlreadyInRange)
{
    for (const auto preset : kPresets)
    {
        const auto settings = Quality::MakeRenderQualitySettings(preset);
        EXPECT_EQ(settings.preset, preset);

        std::uint32_t adjustments = Quality::kRenderQualityUnchanged;
        (void)Quality::ClampRenderQualitySettings(settings, {}, adjustments);
        EXPECT_EQ(adjustments, Quality::kRenderQualityUnchanged)
            << "preset " << static_cast<int>(preset);
    }
}

TEST(RenderQualitySettings, HigherPresetsNeverSpendLess)
{
    for (std::size_t i = 1; i < kPresets.size(); ++i)
    {
        const auto lower = Quality::MakeRenderQualitySettings(kPresets[i - 1]);
        const auto higher = Quality::MakeRenderQualitySettings(kPresets[i]);
        EXPECT_GE(higher.shadows.enabled, lower.shadows.enabled);
        EXPECT_GE(higher.shadows.resolution, lower.shadows.resolution);
        EXPECT_GE(higher.shadows.maxDistance, lower.shadows.maxDistance);
        EXPECT_GE(higher.shadows.filterRadius, lower.shadows.filterRadius);
        EXPECT_GE(higher.shadows.cascades, lower.shadows.cascades);
        EXPECT_GE(higher.resolution.renderScale, lower.resolution.renderScale);
        EXPECT_GE(higher.ambientOcclusion.enabled, lower.ambientOcclusion.enabled);
        EXPECT_LE(higher.ambientOcclusion.halfResolution, lower.ambientOcclusion.halfResolution);
        EXPECT_GE(higher.ambientOcclusion.level, lower.ambientOcclusion.level);
        EXPECT_GE(higher.ambientOcclusion.denoisePasses, lower.ambientOcclusion.denoisePasses);
        EXPECT_GE(higher.bloom.enabled, lower.bloom.enabled);
        EXPECT_GE(higher.bloom.levels, lower.bloom.levels);
        EXPECT_GE(higher.screenSpaceReflections.enabled, lower.screenSpaceReflections.enabled);
        EXPECT_LE(higher.screenSpaceReflections.halfResolution,
                  lower.screenSpaceReflections.halfResolution);
        EXPECT_GE(higher.screenSpaceReflections.steps, lower.screenSpaceReflections.steps);
        EXPECT_GE(higher.contactShadows.enabled, lower.contactShadows.enabled);
        EXPECT_LE(higher.contactShadows.halfResolution, lower.contactShadows.halfResolution);
        EXPECT_GE(higher.contactShadows.steps, lower.contactShadows.steps);
        EXPECT_GE(higher.volumetricFog.enabled, lower.volumetricFog.enabled);
        EXPECT_GE(higher.volumetricFog.width, lower.volumetricFog.width);
        EXPECT_GE(higher.volumetricFog.height, lower.volumetricFog.height);
        EXPECT_GE(higher.volumetricFog.slices, lower.volumetricFog.slices);
        EXPECT_GE(higher.localShadows.enabled, lower.localShadows.enabled);
        EXPECT_GE(higher.localShadows.resolution, lower.localShadows.resolution);
        EXPECT_GE(higher.localShadows.layers, lower.localShadows.layers);
        EXPECT_GE(higher.indirectLight.enabled, lower.indirectLight.enabled);
        EXPECT_GE(higher.indirectLight.probes, lower.indirectLight.probes);
        EXPECT_GE(higher.indirectLight.probesPerFrame, lower.indirectLight.probesPerFrame);
        EXPECT_GE(higher.depthOfField.enabled, lower.depthOfField.enabled);
        EXPECT_LE(higher.depthOfField.halfResolution, lower.depthOfField.halfResolution);
        EXPECT_GE(higher.depthOfField.samples, lower.depthOfField.samples);
        EXPECT_GE(higher.motionBlur.enabled, lower.motionBlur.enabled);
        EXPECT_GE(higher.motionBlur.samples, lower.motionBlur.samples);
        EXPECT_GT(higher.geometry.lodDistanceScale, lower.geometry.lodDistanceScale);
    }
}

TEST(RenderQualitySettings, LowTurnsShadowsOffAndDrawsBelowNativeResolution)
{
    const auto low = Quality::MakeRenderQualitySettings(RenderQualityPreset::Low);
    EXPECT_FALSE(low.shadows.enabled);
    EXPECT_LT(low.resolution.renderScale, 1.0f);
}

TEST(RenderQualitySettings, HighKeepsThePreviousGameShadowLook)
{
    // Games used a 45 m camera-following 2048 map before presets existed.
    const auto high = Quality::MakeRenderQualitySettings(RenderQualityPreset::High);
    EXPECT_TRUE(high.shadows.enabled);
    EXPECT_EQ(high.shadows.resolution, 2048u);
    EXPECT_FLOAT_EQ(high.shadows.maxDistance, 45.0f);
    EXPECT_EQ(high.shadows.filterRadius, 1u);
    EXPECT_FLOAT_EQ(high.resolution.renderScale, 1.0f);
}

TEST(RenderQualitySettings, CascadesGrowFromTwoToFourWithThePreset)
{
    const auto medium = Quality::MakeRenderQualitySettings(RenderQualityPreset::Medium);
    const auto high = Quality::MakeRenderQualitySettings(RenderQualityPreset::High);
    const auto ultra = Quality::MakeRenderQualitySettings(RenderQualityPreset::Ultra);
    EXPECT_EQ(medium.shadows.cascades, 2u);
    EXPECT_EQ(medium.shadows.resolution, 1024u);
    EXPECT_FLOAT_EQ(medium.shadows.maxDistance, 30.0f);
    EXPECT_EQ(high.shadows.cascades, 3u);
    EXPECT_EQ(ultra.shadows.cascades, 4u);
    // Each cascade has a map of its own, so Ultra keeps 2048 per cascade.
    EXPECT_EQ(ultra.shadows.resolution, 2048u);
    EXPECT_FLOAT_EQ(ultra.shadows.maxDistance, 60.0f);
}

TEST(RenderQualitySettings, RecommendationFollowsTheAdapterClass)
{
    using Quality::RenderAdapterClass;
    EXPECT_EQ(Quality::RecommendRenderQualityPreset(RenderAdapterClass::Discrete),
              RenderQualityPreset::Ultra);
    EXPECT_EQ(Quality::RecommendRenderQualityPreset(RenderAdapterClass::Integrated),
              RenderQualityPreset::Medium);
    EXPECT_EQ(Quality::RecommendRenderQualityPreset(RenderAdapterClass::Software),
              RenderQualityPreset::Low);
    EXPECT_EQ(Quality::RecommendRenderQualityPreset(RenderAdapterClass::Unknown),
              RenderQualityPreset::Low);
}

TEST(RenderQualitySettings, OutOfRangeValuesAreClampedAndNamed)
{
    Quality::RenderQualitySettings wild{};
    wild.shadows.resolution = 1u;
    wild.shadows.maxDistance = std::numeric_limits<float>::quiet_NaN();
    wild.shadows.filterRadius = 9u;
    wild.shadows.cascades = 7u;
    wild.resolution.renderScale = 4.0f;

    std::uint32_t adjustments = Quality::kRenderQualityUnchanged;
    const auto clamped = Quality::ClampRenderQualitySettings(wild, {}, adjustments);
    EXPECT_EQ(clamped.shadows.resolution, Quality::kMinShadowResolution);
    EXPECT_FLOAT_EQ(clamped.shadows.maxDistance, Quality::kMinShadowDistance);
    EXPECT_EQ(clamped.shadows.filterRadius, Quality::kMaxShadowFilterRadius);
    EXPECT_EQ(clamped.shadows.cascades, Quality::kMaxShadowCascades);
    EXPECT_FLOAT_EQ(clamped.resolution.renderScale, Quality::kMaxRenderScale);
    EXPECT_TRUE(adjustments & Quality::kShadowResolutionClamped);
    EXPECT_TRUE(adjustments & Quality::kShadowDistanceClamped);
    EXPECT_TRUE(adjustments & Quality::kShadowFilterClamped);
    EXPECT_TRUE(adjustments & Quality::kShadowCascadesClamped);
    EXPECT_TRUE(adjustments & Quality::kRenderScaleClamped);
    EXPECT_FALSE(adjustments & Quality::kShadowResolutionAboveDeviceMax);

    wild.resolution.renderScale = 0.0f;
    wild.shadows.cascades = 0u;
    adjustments = Quality::kRenderQualityUnchanged;
    EXPECT_FLOAT_EQ(
        Quality::ClampRenderQualitySettings(wild, {}, adjustments).resolution.renderScale,
        Quality::kMinRenderScale);
    EXPECT_EQ(Quality::ClampRenderQualitySettings(wild, {}, adjustments).shadows.cascades,
              Quality::kMinShadowCascades);
}

TEST(RenderQualitySettings, CascadesShareTheShadowMemoryBudget)
{
    EXPECT_EQ(Quality::MaxShadowResolutionForCascades(1u), 8192u);
    EXPECT_EQ(Quality::MaxShadowResolutionForCascades(2u), 5792u);
    EXPECT_EQ(Quality::MaxShadowResolutionForCascades(4u), 4096u);

    // One cascade keeps the largest map.
    Quality::RenderQualitySettings single{};
    single.shadows.resolution = Quality::kMaxShadowResolution;
    single.shadows.cascades = 1u;
    std::uint32_t adjustments = Quality::kRenderQualityUnchanged;
    EXPECT_EQ(Quality::ClampRenderQualitySettings(single, {}, adjustments).shadows.resolution,
              8192u);
    EXPECT_EQ(adjustments, Quality::kRenderQualityUnchanged);

    // Four cascades of that size would take 1 GiB, so each is made smaller.
    auto four = single;
    four.shadows.cascades = 4u;
    adjustments = Quality::kRenderQualityUnchanged;
    const auto applied = Quality::ClampRenderQualitySettings(four, {}, adjustments);
    EXPECT_EQ(applied.shadows.resolution, 4096u);
    EXPECT_EQ(applied.shadows.cascades, 4u);
    EXPECT_EQ(adjustments, Quality::kShadowMemoryBudgetClamped);

    // Every preset fits the budget as it is.
    for (const auto preset : kPresets)
    {
        adjustments = Quality::kRenderQualityUnchanged;
        (void)Quality::ClampRenderQualitySettings(
            Quality::MakeRenderQualitySettings(preset), {}, adjustments);
        EXPECT_EQ(adjustments, Quality::kRenderQualityUnchanged);
    }
}

TEST(RenderQualitySettings, DeviceTextureLimitCapsTheShadowMap)
{
    auto ultra = Quality::MakeRenderQualitySettings(RenderQualityPreset::Ultra);
    Quality::RenderQualityLimits limits{};
    limits.maxTexture2DSize = 1024u;

    std::uint32_t adjustments = Quality::kRenderQualityUnchanged;
    const auto applied = Quality::ClampRenderQualitySettings(ultra, limits, adjustments);
    EXPECT_EQ(applied.shadows.resolution, 1024u);
    EXPECT_EQ(adjustments, Quality::kShadowResolutionAboveDeviceMax);
    // Everything else the caller asked for survives.
    EXPECT_FLOAT_EQ(applied.shadows.maxDistance, ultra.shadows.maxDistance);
    EXPECT_EQ(applied.shadows.filterRadius, ultra.shadows.filterRadius);
    EXPECT_EQ(applied.shadows.cascades, ultra.shadows.cascades);
    EXPECT_EQ(applied.preset, RenderQualityPreset::Ultra);
}

TEST(RenderQualitySettings, AntiAliasingIsOffOnLowAndGrowsWithThePreset)
{
    using Quality::AntiAliasingMode;
    using Quality::SmaaPreset;
    const auto low = Quality::MakeRenderQualitySettings(RenderQualityPreset::Low);
    const auto medium = Quality::MakeRenderQualitySettings(RenderQualityPreset::Medium);
    const auto high = Quality::MakeRenderQualitySettings(RenderQualityPreset::High);
    const auto ultra = Quality::MakeRenderQualitySettings(RenderQualityPreset::Ultra);
    EXPECT_EQ(low.antiAliasing.mode, AntiAliasingMode::Off);
    EXPECT_EQ(medium.antiAliasing.mode, AntiAliasingMode::Smaa);
    EXPECT_EQ(high.antiAliasing.mode, AntiAliasingMode::Taa);
    EXPECT_EQ(ultra.antiAliasing.mode, AntiAliasingMode::Taa);
    EXPECT_EQ(medium.antiAliasing.smaa, SmaaPreset::Medium);
    EXPECT_EQ(high.antiAliasing.smaa, SmaaPreset::High);
    EXPECT_EQ(ultra.antiAliasing.smaa, SmaaPreset::Ultra);

    // A default-built settings value is the High look.
    const Quality::RenderQualitySettings defaults{};
    EXPECT_EQ(defaults.antiAliasing.mode, AntiAliasingMode::Taa);
    EXPECT_EQ(defaults.antiAliasing.smaa, SmaaPreset::High);
}

TEST(RenderQualitySettings, UnknownAntiAliasingValuesAreClampedAndNamed)
{
    Quality::RenderQualitySettings wild{};
    wild.antiAliasing.mode = static_cast<Quality::AntiAliasingMode>(7);
    wild.antiAliasing.smaa = static_cast<Quality::SmaaPreset>(9);

    std::uint32_t adjustments = Quality::kRenderQualityUnchanged;
    const auto clamped = Quality::ClampRenderQualitySettings(wild, {}, adjustments);
    EXPECT_EQ(clamped.antiAliasing.mode, Quality::AntiAliasingMode::Off);
    EXPECT_EQ(clamped.antiAliasing.smaa, Quality::SmaaPreset::Ultra);
    EXPECT_EQ(adjustments, Quality::kAntiAliasingClamped);
}

TEST(RenderQualitySettings, SkyReflectionsGrowWithThePreset)
{
    const auto sizeOf = [](RenderQualityPreset preset)
    { return Quality::MakeRenderQualitySettings(preset).reflections.environmentSize; };
    EXPECT_EQ(sizeOf(RenderQualityPreset::Low), 64u);
    EXPECT_EQ(sizeOf(RenderQualityPreset::Medium), 128u);
    EXPECT_EQ(sizeOf(RenderQualityPreset::High), 256u);
    EXPECT_EQ(sizeOf(RenderQualityPreset::Ultra), 512u);
    EXPECT_EQ(Quality::RenderQualitySettings{}.reflections.environmentSize, 256u);
}

TEST(RenderQualitySettings, TheReflectionProbeIsOffOnlyOnLow)
{
    const auto probeOf = [](RenderQualityPreset preset)
    { return Quality::MakeRenderQualitySettings(preset).reflections.probe; };
    EXPECT_FALSE(probeOf(RenderQualityPreset::Low));
    EXPECT_TRUE(probeOf(RenderQualityPreset::Medium));
    EXPECT_TRUE(probeOf(RenderQualityPreset::High));
    EXPECT_TRUE(probeOf(RenderQualityPreset::Ultra));
}

TEST(RenderQualitySettings, ReflectionSizesBecomePowersOfTwoTheDeviceHolds)
{
    const auto clamp = [](std::uint32_t size, std::uint32_t deviceMax, std::uint32_t& adjustments)
    {
        Quality::RenderQualitySettings settings{};
        settings.reflections.environmentSize = size;
        Quality::RenderQualityLimits limits{};
        limits.maxTexture2DSize = deviceMax;
        adjustments = Quality::kRenderQualityUnchanged;
        return Quality::ClampRenderQualitySettings(settings, limits, adjustments)
            .reflections.environmentSize;
    };
    std::uint32_t adjustments = 0;
    EXPECT_EQ(clamp(0u, 16384u, adjustments), 0u) << "zero stays off";
    EXPECT_EQ(adjustments, Quality::kRenderQualityUnchanged);
    EXPECT_EQ(clamp(256u, 16384u, adjustments), 256u);
    EXPECT_EQ(adjustments, Quality::kRenderQualityUnchanged);
    EXPECT_EQ(clamp(300u, 16384u, adjustments), 256u);
    EXPECT_EQ(adjustments, Quality::kReflectionClamped);
    EXPECT_EQ(clamp(5u, 16384u, adjustments), Quality::kMinEnvironmentSize);
    EXPECT_EQ(adjustments, Quality::kReflectionClamped);
    EXPECT_EQ(clamp(9000u, 16384u, adjustments), Quality::kMaxEnvironmentSize);
    EXPECT_EQ(adjustments, Quality::kReflectionClamped);
    EXPECT_EQ(clamp(512u, 200u, adjustments), 128u);
    EXPECT_NE(adjustments & Quality::kReflectionClamped, 0u);
}

TEST(RenderQualitySettings, AmbientOcclusionIsOffOnLowAndSharpensWithThePreset)
{
    using Quality::AmbientOcclusionLevel;
    const auto aoOf = [](RenderQualityPreset preset)
    { return Quality::MakeRenderQualitySettings(preset).ambientOcclusion; };
    const auto low = aoOf(RenderQualityPreset::Low);
    const auto medium = aoOf(RenderQualityPreset::Medium);
    const auto high = aoOf(RenderQualityPreset::High);
    const auto ultra = aoOf(RenderQualityPreset::Ultra);
    EXPECT_FALSE(low.enabled);
    EXPECT_TRUE(medium.enabled);
    EXPECT_TRUE(high.enabled);
    EXPECT_TRUE(ultra.enabled);

    EXPECT_TRUE(medium.halfResolution);
    EXPECT_EQ(medium.level, AmbientOcclusionLevel::Low);
    EXPECT_EQ(medium.denoisePasses, 2u);
    EXPECT_FALSE(high.halfResolution);
    EXPECT_EQ(high.level, AmbientOcclusionLevel::Medium);
    EXPECT_EQ(high.denoisePasses, 2u);
    EXPECT_FALSE(ultra.halfResolution);
    EXPECT_EQ(ultra.level, AmbientOcclusionLevel::High);
    EXPECT_EQ(ultra.denoisePasses, 3u);
    for (const auto& ao : {low, medium, high, ultra})
        EXPECT_FLOAT_EQ(ao.radius, 0.5f);

    // A default-built settings value is the High look.
    const Quality::RenderQualitySettings defaults{};
    EXPECT_TRUE(defaults.ambientOcclusion.enabled);
    EXPECT_FALSE(defaults.ambientOcclusion.halfResolution);
    EXPECT_EQ(defaults.ambientOcclusion.level, AmbientOcclusionLevel::Medium);
    EXPECT_EQ(defaults.ambientOcclusion.denoisePasses, 2u);
}

TEST(RenderQualitySettings, OutOfRangeAmbientOcclusionValuesAreClampedAndNamed)
{
    const auto clamp = [](const Quality::AmbientOcclusionQuality& ao, std::uint32_t& adjustments)
    {
        Quality::RenderQualitySettings settings{};
        settings.ambientOcclusion = ao;
        adjustments = Quality::kRenderQualityUnchanged;
        return Quality::ClampRenderQualitySettings(settings, {}, adjustments).ambientOcclusion;
    };
    std::uint32_t adjustments = 0;

    Quality::AmbientOcclusionQuality ao{};
    ao.level = static_cast<Quality::AmbientOcclusionLevel>(8);
    EXPECT_EQ(clamp(ao, adjustments).level, Quality::AmbientOcclusionLevel::Ultra);
    EXPECT_EQ(adjustments, Quality::kAmbientOcclusionClamped);

    ao = {};
    ao.denoisePasses = 0u;
    EXPECT_EQ(clamp(ao, adjustments).denoisePasses, Quality::kMinAmbientOcclusionDenoisePasses);
    EXPECT_EQ(adjustments, Quality::kAmbientOcclusionClamped);
    ao.denoisePasses = 7u;
    EXPECT_EQ(clamp(ao, adjustments).denoisePasses, Quality::kMaxAmbientOcclusionDenoisePasses);
    EXPECT_EQ(adjustments, Quality::kAmbientOcclusionClamped);

    ao = {};
    ao.radius = 40.0f;
    EXPECT_FLOAT_EQ(clamp(ao, adjustments).radius, Quality::kMaxAmbientOcclusionRadius);
    EXPECT_EQ(adjustments, Quality::kAmbientOcclusionClamped);
    ao.radius = std::numeric_limits<float>::quiet_NaN();
    EXPECT_FLOAT_EQ(clamp(ao, adjustments).radius, Quality::kMinAmbientOcclusionRadius);
    EXPECT_EQ(adjustments, Quality::kAmbientOcclusionClamped);

    // Off is a choice, not a value out of range.
    ao = {};
    ao.enabled = false;
    EXPECT_FALSE(clamp(ao, adjustments).enabled);
    EXPECT_EQ(adjustments, Quality::kRenderQualityUnchanged);
}

TEST(RenderQualitySettings, BloomIsOffOnLowAndReachesFartherWithThePreset)
{
    const auto bloomOf = [](RenderQualityPreset preset)
    { return Quality::MakeRenderQualitySettings(preset).bloom; };
    EXPECT_FALSE(bloomOf(RenderQualityPreset::Low).enabled);
    EXPECT_TRUE(bloomOf(RenderQualityPreset::Medium).enabled);
    EXPECT_EQ(bloomOf(RenderQualityPreset::Medium).levels, 4u);
    EXPECT_EQ(bloomOf(RenderQualityPreset::High).levels, 6u);
    EXPECT_EQ(bloomOf(RenderQualityPreset::Ultra).levels, 6u);

    const Quality::RenderQualitySettings defaults{};
    EXPECT_TRUE(defaults.bloom.enabled);
    EXPECT_EQ(defaults.bloom.levels, 6u);
}

TEST(RenderQualitySettings, BloomLevelsAreClampedAndNamed)
{
    const auto clamp = [](std::uint32_t levels, std::uint32_t& adjustments)
    {
        Quality::RenderQualitySettings settings{};
        settings.bloom.levels = levels;
        adjustments = Quality::kRenderQualityUnchanged;
        return Quality::ClampRenderQualitySettings(settings, {}, adjustments).bloom.levels;
    };
    std::uint32_t adjustments = 0;
    EXPECT_EQ(clamp(0u, adjustments), Quality::kMinBloomLevels);
    EXPECT_EQ(adjustments, Quality::kBloomClamped);
    EXPECT_EQ(clamp(20u, adjustments), Quality::kMaxBloomLevels);
    EXPECT_EQ(adjustments, Quality::kBloomClamped);
    EXPECT_EQ(clamp(5u, adjustments), 5u);
    EXPECT_EQ(adjustments, Quality::kRenderQualityUnchanged);
}

TEST(RenderQualitySettings, ScreenSpaceReflectionsAreOffOnLowAndTraceFartherWithThePreset)
{
    const auto low = Quality::MakeRenderQualitySettings(RenderQualityPreset::Low);
    const auto medium = Quality::MakeRenderQualitySettings(RenderQualityPreset::Medium);
    const auto high = Quality::MakeRenderQualitySettings(RenderQualityPreset::High);
    const auto ultra = Quality::MakeRenderQualitySettings(RenderQualityPreset::Ultra);
    EXPECT_FALSE(low.screenSpaceReflections.enabled);
    EXPECT_TRUE(medium.screenSpaceReflections.enabled);
    EXPECT_TRUE(medium.screenSpaceReflections.halfResolution);
    EXPECT_EQ(medium.screenSpaceReflections.steps, 32u);
    EXPECT_FALSE(high.screenSpaceReflections.halfResolution);
    EXPECT_EQ(high.screenSpaceReflections.steps, 48u);
    EXPECT_FALSE(ultra.screenSpaceReflections.halfResolution);
    EXPECT_EQ(ultra.screenSpaceReflections.steps, 64u);

    const Quality::RenderQualitySettings defaults{};
    EXPECT_TRUE(defaults.screenSpaceReflections.enabled);
    EXPECT_EQ(defaults.screenSpaceReflections.steps, 48u);
}

TEST(RenderQualitySettings, ScreenSpaceReflectionStepsAreClampedAndNamed)
{
    const auto clamp = [](std::uint32_t steps, std::uint32_t& adjustments)
    {
        Quality::RenderQualitySettings settings{};
        settings.screenSpaceReflections.steps = steps;
        adjustments = Quality::kRenderQualityUnchanged;
        return Quality::ClampRenderQualitySettings(settings, {}, adjustments)
            .screenSpaceReflections.steps;
    };
    std::uint32_t adjustments = 0;
    EXPECT_EQ(clamp(1u, adjustments), Quality::kMinScreenSpaceReflectionSteps);
    EXPECT_EQ(adjustments, Quality::kScreenSpaceReflectionClamped);
    EXPECT_EQ(clamp(500u, adjustments), Quality::kMaxScreenSpaceReflectionSteps);
    EXPECT_EQ(adjustments, Quality::kScreenSpaceReflectionClamped);
    EXPECT_EQ(clamp(40u, adjustments), 40u);
    EXPECT_EQ(adjustments, Quality::kRenderQualityUnchanged);
}

TEST(RenderQualitySettings, ContactShadowsAreOffOnLowAndTakeMoreStepsWithThePreset)
{
    const auto low = Quality::MakeRenderQualitySettings(RenderQualityPreset::Low);
    const auto medium = Quality::MakeRenderQualitySettings(RenderQualityPreset::Medium);
    const auto high = Quality::MakeRenderQualitySettings(RenderQualityPreset::High);
    const auto ultra = Quality::MakeRenderQualitySettings(RenderQualityPreset::Ultra);
    EXPECT_FALSE(low.contactShadows.enabled);
    EXPECT_TRUE(medium.contactShadows.enabled);
    EXPECT_TRUE(medium.contactShadows.halfResolution);
    EXPECT_EQ(medium.contactShadows.steps, 8u);
    EXPECT_FALSE(high.contactShadows.halfResolution);
    EXPECT_EQ(high.contactShadows.steps, 16u);
    EXPECT_FALSE(ultra.contactShadows.halfResolution);
    EXPECT_EQ(ultra.contactShadows.steps, 24u);

    const Quality::RenderQualitySettings defaults{};
    EXPECT_TRUE(defaults.contactShadows.enabled);
    EXPECT_EQ(defaults.contactShadows.steps, 16u);
}

TEST(RenderQualitySettings, ContactShadowStepsAreClampedAndNamed)
{
    const auto clamp = [](std::uint32_t steps, std::uint32_t& adjustments) {
        Quality::RenderQualitySettings settings{};
        settings.contactShadows.steps = steps;
        adjustments = Quality::kRenderQualityUnchanged;
        return Quality::ClampRenderQualitySettings(settings, {}, adjustments).contactShadows.steps;
    };
    std::uint32_t adjustments = 0;
    EXPECT_EQ(clamp(1u, adjustments), Quality::kMinContactShadowSteps);
    EXPECT_EQ(adjustments, Quality::kContactShadowClamped);
    EXPECT_EQ(clamp(500u, adjustments), Quality::kMaxContactShadowSteps);
    EXPECT_EQ(adjustments, Quality::kContactShadowClamped);
    EXPECT_EQ(clamp(12u, adjustments), 12u);
    EXPECT_EQ(adjustments, Quality::kRenderQualityUnchanged);
}

TEST(RenderQualitySettings, VolumetricFogIsOffOnLowAndHasMoreCellsWithThePreset)
{
    const auto low = Quality::MakeRenderQualitySettings(RenderQualityPreset::Low);
    const auto medium = Quality::MakeRenderQualitySettings(RenderQualityPreset::Medium);
    const auto high = Quality::MakeRenderQualitySettings(RenderQualityPreset::High);
    const auto ultra = Quality::MakeRenderQualitySettings(RenderQualityPreset::Ultra);
    EXPECT_FALSE(low.volumetricFog.enabled);
    EXPECT_TRUE(medium.volumetricFog.enabled);
    const auto grid = [](const Quality::VolumetricFogQuality& fog) {
        return std::array<std::uint32_t, 3>{fog.width, fog.height, fog.slices};
    };
    EXPECT_EQ(grid(medium.volumetricFog), (std::array<std::uint32_t, 3>{80u, 45u, 32u}));
    EXPECT_EQ(grid(high.volumetricFog), (std::array<std::uint32_t, 3>{160u, 90u, 64u}));
    EXPECT_EQ(grid(ultra.volumetricFog), (std::array<std::uint32_t, 3>{160u, 90u, 128u}));
    EXPECT_EQ(grid(Quality::RenderQualitySettings{}.volumetricFog), grid(high.volumetricFog));
}

TEST(RenderQualitySettings, VolumetricFogCellsAreClampedAndNamed)
{
    Quality::RenderQualitySettings settings{};
    settings.volumetricFog.width = 4u;
    settings.volumetricFog.height = 1000u;
    settings.volumetricFog.slices = 0u;
    std::uint32_t adjustments = Quality::kRenderQualityUnchanged;
    const auto fog = Quality::ClampRenderQualitySettings(settings, {}, adjustments).volumetricFog;
    EXPECT_EQ(fog.width, Quality::kMinVolumetricFogWidth);
    EXPECT_EQ(fog.height, Quality::kMaxVolumetricFogCells);
    EXPECT_EQ(fog.slices, Quality::kMinVolumetricFogSlices);
    EXPECT_EQ(adjustments, Quality::kVolumetricFogClamped);

    adjustments = Quality::kRenderQualityUnchanged;
    (void)Quality::ClampRenderQualitySettings(Quality::RenderQualitySettings{}, {}, adjustments);
    EXPECT_EQ(adjustments, Quality::kRenderQualityUnchanged);
}

TEST(RenderQualitySettings, LocalShadowsAreOffOnLowAndHoldMoreLightsWithThePreset)
{
    const auto low = Quality::MakeRenderQualitySettings(RenderQualityPreset::Low);
    const auto medium = Quality::MakeRenderQualitySettings(RenderQualityPreset::Medium);
    const auto high = Quality::MakeRenderQualitySettings(RenderQualityPreset::High);
    const auto ultra = Quality::MakeRenderQualitySettings(RenderQualityPreset::Ultra);
    EXPECT_FALSE(low.localShadows.enabled);
    EXPECT_TRUE(medium.localShadows.enabled);
    EXPECT_EQ(medium.localShadows.resolution, 512u);
    EXPECT_EQ(medium.localShadows.layers, 12u);
    EXPECT_EQ(high.localShadows.resolution, 1024u);
    EXPECT_EQ(high.localShadows.layers, 24u);
    EXPECT_EQ(ultra.localShadows.resolution, 1024u);
    EXPECT_EQ(ultra.localShadows.layers, Quality::kMaxLocalShadowLayers);
    EXPECT_EQ(Quality::RenderQualitySettings{}.localShadows.layers, high.localShadows.layers);
}

TEST(RenderQualitySettings, LocalShadowsAreClampedToTheirRangeAndBudget)
{
    Quality::RenderQualitySettings settings{};
    settings.localShadows.resolution = 64u;
    settings.localShadows.layers = 100u;
    std::uint32_t adjustments = Quality::kRenderQualityUnchanged;
    auto local = Quality::ClampRenderQualitySettings(settings, {}, adjustments).localShadows;
    EXPECT_EQ(local.resolution, Quality::kMinLocalShadowResolution);
    EXPECT_EQ(local.layers, Quality::kMaxLocalShadowLayers);
    EXPECT_EQ(adjustments, Quality::kLocalShadowClamped);

    // 36 layers of 2048 would take 576 MB: the side shrinks to fit.
    settings.localShadows.resolution = Quality::kMaxLocalShadowResolution;
    adjustments = Quality::kRenderQualityUnchanged;
    local = Quality::ClampRenderQualitySettings(settings, {}, adjustments).localShadows;
    EXPECT_EQ(adjustments, Quality::kLocalShadowClamped);
    EXPECT_LE(std::uint64_t{local.resolution} * local.resolution * 4u * local.layers,
              Quality::kMaxLocalShadowMapBytes);
    EXPECT_GT(local.resolution, 1024u);

    // A device that holds no texture that large.
    settings.localShadows.resolution = 1024u;
    settings.localShadows.layers = 6u;
    Quality::RenderQualityLimits limits{};
    limits.maxTexture2DSize = 512u;
    adjustments = Quality::kRenderQualityUnchanged;
    local = Quality::ClampRenderQualitySettings(settings, limits, adjustments).localShadows;
    EXPECT_EQ(local.resolution, 512u);
    EXPECT_NE(adjustments & Quality::kLocalShadowClamped, 0u);
}

TEST(RenderQualitySettings, IndirectLightIsOffOnLowAndHasMoreProbesWithThePreset)
{
    const auto low = Quality::MakeRenderQualitySettings(RenderQualityPreset::Low);
    const auto medium = Quality::MakeRenderQualitySettings(RenderQualityPreset::Medium);
    const auto high = Quality::MakeRenderQualitySettings(RenderQualityPreset::High);
    const auto ultra = Quality::MakeRenderQualitySettings(RenderQualityPreset::Ultra);
    EXPECT_FALSE(low.indirectLight.enabled);
    EXPECT_TRUE(medium.indirectLight.enabled);
    EXPECT_EQ(medium.indirectLight.probes, 8u);
    EXPECT_EQ(high.indirectLight.probes, 12u);
    EXPECT_EQ(ultra.indirectLight.probes, 16u);
    EXPECT_EQ(medium.indirectLight.probesPerFrame, 8u);
    EXPECT_EQ(high.indirectLight.probesPerFrame, 16u);
    EXPECT_EQ(ultra.indirectLight.probesPerFrame, 32u);
    EXPECT_EQ(Quality::RenderQualitySettings{}.indirectLight.probes, high.indirectLight.probes);
}

TEST(RenderQualitySettings, IndirectLightProbesAreClampedAndNamed)
{
    Quality::RenderQualitySettings settings{};
    settings.indirectLight.probes = 1u;
    settings.indirectLight.probesPerFrame = 1000u;
    std::uint32_t adjustments = Quality::kRenderQualityUnchanged;
    auto indirect = Quality::ClampRenderQualitySettings(settings, {}, adjustments).indirectLight;
    EXPECT_EQ(indirect.probes, Quality::kMinIrradianceProbes);
    EXPECT_EQ(indirect.probesPerFrame, Quality::kMaxIrradianceProbesPerFrame);
    EXPECT_EQ(adjustments, Quality::kIndirectLightClamped);

    settings.indirectLight.probes = 100u;
    settings.indirectLight.probesPerFrame = 0u;
    adjustments = Quality::kRenderQualityUnchanged;
    indirect = Quality::ClampRenderQualitySettings(settings, {}, adjustments).indirectLight;
    EXPECT_EQ(indirect.probes, Quality::kMaxIrradianceProbes);
    EXPECT_EQ(indirect.probesPerFrame, Quality::kMinIrradianceProbesPerFrame);
}

TEST(RenderQualitySettings, DepthOfFieldIsOffOnLowAndGathersMoreWithThePreset)
{
    const auto low = Quality::MakeRenderQualitySettings(RenderQualityPreset::Low);
    const auto medium = Quality::MakeRenderQualitySettings(RenderQualityPreset::Medium);
    const auto high = Quality::MakeRenderQualitySettings(RenderQualityPreset::High);
    const auto ultra = Quality::MakeRenderQualitySettings(RenderQualityPreset::Ultra);
    EXPECT_FALSE(low.depthOfField.enabled);
    EXPECT_TRUE(medium.depthOfField.enabled);
    EXPECT_EQ(medium.depthOfField.samples, 16u);
    EXPECT_EQ(high.depthOfField.samples, 32u);
    EXPECT_EQ(ultra.depthOfField.samples, 48u);
    EXPECT_TRUE(high.depthOfField.halfResolution);
    EXPECT_FALSE(ultra.depthOfField.halfResolution);
    EXPECT_EQ(Quality::RenderQualitySettings{}.depthOfField.samples, high.depthOfField.samples);
}

TEST(RenderQualitySettings, DepthOfFieldSamplesAndBlurAreClampedAndNamed)
{
    Quality::RenderQualitySettings settings{};
    settings.depthOfField.samples = 1u;
    settings.depthOfField.maxBlur = 1.0f;
    std::uint32_t adjustments = Quality::kRenderQualityUnchanged;
    auto dof = Quality::ClampRenderQualitySettings(settings, {}, adjustments).depthOfField;
    EXPECT_EQ(dof.samples, Quality::kMinDepthOfFieldSamples);
    EXPECT_FLOAT_EQ(dof.maxBlur, Quality::kMaxDepthOfFieldBlur);
    EXPECT_EQ(adjustments, Quality::kDepthOfFieldClamped);

    settings.depthOfField.samples = 1000u;
    settings.depthOfField.maxBlur = std::numeric_limits<float>::quiet_NaN();
    adjustments = Quality::kRenderQualityUnchanged;
    dof = Quality::ClampRenderQualitySettings(settings, {}, adjustments).depthOfField;
    EXPECT_EQ(dof.samples, Quality::kMaxDepthOfFieldSamples);
    EXPECT_FLOAT_EQ(dof.maxBlur, Quality::kMinDepthOfFieldBlur);
    EXPECT_EQ(adjustments, Quality::kDepthOfFieldClamped);

    adjustments = Quality::kRenderQualityUnchanged;
    (void)Quality::ClampRenderQualitySettings(Quality::RenderQualitySettings{}, {}, adjustments);
    EXPECT_EQ(adjustments & Quality::kDepthOfFieldClamped, 0u);
}

TEST(RenderQualitySettings, MotionBlurIsOffOnLowAndGathersMoreWithThePreset)
{
    const auto low = Quality::MakeRenderQualitySettings(RenderQualityPreset::Low);
    const auto medium = Quality::MakeRenderQualitySettings(RenderQualityPreset::Medium);
    const auto high = Quality::MakeRenderQualitySettings(RenderQualityPreset::High);
    const auto ultra = Quality::MakeRenderQualitySettings(RenderQualityPreset::Ultra);
    EXPECT_FALSE(low.motionBlur.enabled);
    EXPECT_TRUE(medium.motionBlur.enabled);
    EXPECT_EQ(medium.motionBlur.samples, 8u);
    EXPECT_EQ(high.motionBlur.samples, 12u);
    EXPECT_EQ(ultra.motionBlur.samples, 16u);
    EXPECT_FLOAT_EQ(high.motionBlur.maxBlur, 0.03f);
    EXPECT_EQ(Quality::RenderQualitySettings{}.motionBlur.samples, high.motionBlur.samples);
}

TEST(RenderQualitySettings, MotionBlurSamplesAndLengthAreClampedAndNamed)
{
    Quality::RenderQualitySettings settings{};
    settings.motionBlur.samples = 0u;
    settings.motionBlur.maxBlur = 0.5f;
    std::uint32_t adjustments = Quality::kRenderQualityUnchanged;
    auto blur = Quality::ClampRenderQualitySettings(settings, {}, adjustments).motionBlur;
    EXPECT_EQ(blur.samples, Quality::kMinMotionBlurSamples);
    EXPECT_FLOAT_EQ(blur.maxBlur, Quality::kMaxMotionBlurLength);
    EXPECT_EQ(adjustments, Quality::kMotionBlurClamped);

    settings.motionBlur.samples = 500u;
    settings.motionBlur.maxBlur = -std::numeric_limits<float>::infinity();
    adjustments = Quality::kRenderQualityUnchanged;
    blur = Quality::ClampRenderQualitySettings(settings, {}, adjustments).motionBlur;
    EXPECT_EQ(blur.samples, Quality::kMaxMotionBlurSamples);
    EXPECT_FLOAT_EQ(blur.maxBlur, Quality::kMinMotionBlurLength);
    EXPECT_EQ(adjustments, Quality::kMotionBlurClamped);

    adjustments = Quality::kRenderQualityUnchanged;
    (void)Quality::ClampRenderQualitySettings(Quality::RenderQualitySettings{}, {}, adjustments);
    EXPECT_EQ(adjustments & Quality::kMotionBlurClamped, 0u);
}

TEST(RenderQualitySettings, LodDistancesGrowWithThePresetAndAreClamped)
{
    EXPECT_FLOAT_EQ(
        Quality::MakeRenderQualitySettings(RenderQualityPreset::Low).geometry.lodDistanceScale,
        0.5f);
    EXPECT_FLOAT_EQ(
        Quality::MakeRenderQualitySettings(RenderQualityPreset::Medium).geometry.lodDistanceScale,
        0.75f);
    EXPECT_FLOAT_EQ(
        Quality::MakeRenderQualitySettings(RenderQualityPreset::High).geometry.lodDistanceScale,
        1.0f);
    EXPECT_FLOAT_EQ(
        Quality::MakeRenderQualitySettings(RenderQualityPreset::Ultra).geometry.lodDistanceScale,
        1.5f);
    EXPECT_FLOAT_EQ(Quality::RenderQualitySettings{}.geometry.lodDistanceScale, 1.0f);

    Quality::RenderQualitySettings settings{};
    for (const auto [given, kept] : {std::pair{0.0f, Quality::kMinLodDistanceScale},
                                     std::pair{100.0f, Quality::kMaxLodDistanceScale},
                                     std::pair{std::numeric_limits<float>::quiet_NaN(), 1.0f}})
    {
        settings.geometry.lodDistanceScale = given;
        std::uint32_t adjustments = Quality::kRenderQualityUnchanged;
        const auto applied = Quality::ClampRenderQualitySettings(settings, {}, adjustments);
        EXPECT_FLOAT_EQ(applied.geometry.lodDistanceScale, kept);
        EXPECT_EQ(adjustments, Quality::kGeometryClamped);
    }
    std::uint32_t adjustments = Quality::kRenderQualityUnchanged;
    (void)Quality::ClampRenderQualitySettings(Quality::RenderQualitySettings{}, {}, adjustments);
    EXPECT_EQ(adjustments & Quality::kGeometryClamped, 0u);
}

TEST(RenderQualitySettings, EveryPresetKeepsStillShadowLayersAndShrinksFarOnes)
{
    for (const auto preset : {RenderQualityPreset::Low,
                              RenderQualityPreset::Medium,
                              RenderQualityPreset::High,
                              RenderQualityPreset::Ultra})
    {
        const auto settings = Quality::MakeRenderQualitySettings(preset);
        EXPECT_TRUE(settings.localShadows.reuse);
        EXPECT_TRUE(settings.localShadows.scaleWithDistance);
    }
    auto settings = Quality::MakeRenderQualitySettings(RenderQualityPreset::High);
    settings.localShadows.reuse = false;
    settings.localShadows.scaleWithDistance = false;
    std::uint32_t adjustments = Quality::kRenderQualityUnchanged;
    const auto applied = Quality::ClampRenderQualitySettings(settings, {}, adjustments);
    EXPECT_FALSE(applied.localShadows.reuse);
    EXPECT_FALSE(applied.localShadows.scaleWithDistance);
    EXPECT_EQ(adjustments & Quality::kLocalShadowClamped, 0u);
}

TEST(RenderQualitySettings, EveryPresetDrawsTheSameMeshInstanced)
{
    for (const auto preset : {RenderQualityPreset::Low,
                              RenderQualityPreset::Medium,
                              RenderQualityPreset::High,
                              RenderQualityPreset::Ultra})
        EXPECT_TRUE(Quality::MakeRenderQualitySettings(preset).geometry.instancing);

    // Turning it off is kept as given and changes nothing else.
    auto settings = Quality::MakeRenderQualitySettings(RenderQualityPreset::High);
    settings.geometry.instancing = false;
    std::uint32_t adjustments = Quality::kRenderQualityUnchanged;
    const auto applied = Quality::ClampRenderQualitySettings(settings, {}, adjustments);
    EXPECT_FALSE(applied.geometry.instancing);
    EXPECT_EQ(adjustments & Quality::kGeometryClamped, 0u);
}

TEST(RenderQualitySettings, NullBackendReportsWhatItWasGiven)
{
    SagaEngine::Render::Backend::NullRenderBackend backend;
    EXPECT_TRUE(backend.QualityReport().supported);

    auto settings = Quality::MakeRenderQualitySettings(RenderQualityPreset::Medium);
    settings.resolution.renderScale = 0.1f;
    backend.SetQualitySettings(settings);

    const auto report = backend.QualityReport();
    EXPECT_TRUE(report.supported);
    EXPECT_FLOAT_EQ(report.requested.resolution.renderScale, 0.1f);
    EXPECT_FLOAT_EQ(report.applied.resolution.renderScale, Quality::kMinRenderScale);
    EXPECT_EQ(report.adjustments, Quality::kRenderScaleClamped);
}

TEST(RenderQualitySettings, BackendsWithoutQualitySupportSaySo)
{
    namespace Backend = SagaEngine::Render::Backend;
    namespace Render = SagaEngine::Render;

    // A backend that does not override the quality calls reports that it
    // ignores them instead of pretending the settings took effect.
    struct IgnoringBackend final : Backend::IRenderBackend
    {
        bool Initialize(const Backend::SwapchainDesc&) override { return true; }
        void Shutdown() override {}
        void OnResize(std::uint32_t, std::uint32_t) override {}
        Render::World::MeshId CreateMesh(const Render::MeshAsset&) override
        {
            return Render::World::MeshId::kInvalid;
        }
        Render::World::MaterialId CreateMaterial(const Render::MaterialRuntime&) override
        {
            return Render::World::MaterialId::kInvalid;
        }
        void DestroyMesh(Render::World::MeshId) override {}
        void DestroyMaterial(Render::World::MaterialId) override {}
        Render::TextureHandle CreateTexture(std::uint32_t,
                                            std::uint32_t,
                                            const std::uint8_t*) override
        {
            return Render::TextureHandle{};
        }
        void DestroyTexture(Render::TextureHandle) override {}
        void BeginFrame() override {}
        void Submit(const Render::Scene::Camera&, const Render::Scene::RenderView&) override {}
        void EndFrame() override {}
    };

    IgnoringBackend backend;
    backend.SetQualitySettings(Quality::MakeRenderQualitySettings(RenderQualityPreset::Ultra));
    EXPECT_FALSE(backend.QualityReport().supported);
}

TEST(RenderQualitySettings, ParticleBudgetsGrowWithThePresetAndStayInRange)
{
    std::uint32_t last = 0u;
    for (const auto preset : {RenderQualityPreset::Low,
                              RenderQualityPreset::Medium,
                              RenderQualityPreset::High,
                              RenderQualityPreset::Ultra})
    {
        const auto settings = Quality::MakeRenderQualitySettings(preset);
        EXPECT_TRUE(settings.particles.enabled);
        EXPECT_GT(settings.particles.budget, last);
        last = settings.particles.budget;
    }
    EXPECT_EQ(Quality::MakeRenderQualitySettings(RenderQualityPreset::High).particles.budget,
              65536u);

    for (const auto [asked, kept] : {std::pair{0u, Quality::kMinParticleBudget},
                                     std::pair{100u, Quality::kMinParticleBudget},
                                     std::pair{4000000u, Quality::kMaxParticleBudget}})
    {
        auto settings = Quality::MakeRenderQualitySettings(RenderQualityPreset::High);
        settings.particles.budget = asked;
        std::uint32_t adjustments = Quality::kRenderQualityUnchanged;
        const auto applied = Quality::ClampRenderQualitySettings(settings, {}, adjustments);
        EXPECT_EQ(applied.particles.budget, kept);
        EXPECT_NE(adjustments & Quality::kParticlesClamped, 0u);
    }
    auto settings = Quality::MakeRenderQualitySettings(RenderQualityPreset::Low);
    settings.particles.enabled = false;
    std::uint32_t adjustments = Quality::kRenderQualityUnchanged;
    const auto applied = Quality::ClampRenderQualitySettings(settings, {}, adjustments);
    EXPECT_FALSE(applied.particles.enabled);
    EXPECT_EQ(adjustments & Quality::kParticlesClamped, 0u);
}

TEST(RenderQualitySettings, DecalLimitsGrowWithThePresetAndStayInRange)
{
    const auto low = Quality::MakeRenderQualitySettings(RenderQualityPreset::Low);
    const auto medium = Quality::MakeRenderQualitySettings(RenderQualityPreset::Medium);
    const auto high = Quality::MakeRenderQualitySettings(RenderQualityPreset::High);
    const auto ultra = Quality::MakeRenderQualitySettings(RenderQualityPreset::Ultra);
    for (const auto* settings : {&low, &medium, &high, &ultra})
        EXPECT_TRUE(settings->decals.enabled);
    EXPECT_LT(low.decals.maxDecals, medium.decals.maxDecals);
    EXPECT_LT(medium.decals.maxDecals, high.decals.maxDecals);
    EXPECT_EQ(high.decals.maxDecals, Quality::kMaxDecals);
    EXPECT_LT(low.decals.textureSize, high.decals.textureSize);
    EXPECT_LT(high.decals.textureSize, ultra.decals.textureSize);

    struct Case
    {
        std::uint32_t decals, size, keptDecals, keptSize;
    };
    for (const auto c : {Case{0u, 512u, 1u, 512u},
                         Case{500u, 512u, Quality::kMaxDecals, 512u},
                         Case{16u, 700u, 16u, 512u},
                         Case{16u, 50u, 16u, Quality::kMinDecalTextureSize},
                         Case{16u, 9000u, 16u, Quality::kMaxDecalTextureSize}})
    {
        auto settings = high;
        settings.decals.maxDecals = c.decals;
        settings.decals.textureSize = c.size;
        std::uint32_t adjustments = Quality::kRenderQualityUnchanged;
        const auto applied = Quality::ClampRenderQualitySettings(settings, {}, adjustments);
        EXPECT_EQ(applied.decals.maxDecals, c.keptDecals);
        EXPECT_EQ(applied.decals.textureSize, c.keptSize);
        EXPECT_NE(adjustments & Quality::kDecalsClamped, 0u);
    }
    auto settings = low;
    settings.decals.enabled = false;
    std::uint32_t adjustments = Quality::kRenderQualityUnchanged;
    const auto applied = Quality::ClampRenderQualitySettings(settings, {}, adjustments);
    EXPECT_FALSE(applied.decals.enabled);
    EXPECT_EQ(adjustments & Quality::kDecalsClamped, 0u);
}
