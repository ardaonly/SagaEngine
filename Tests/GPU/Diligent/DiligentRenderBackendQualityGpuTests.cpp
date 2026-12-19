// SPDX-License-Identifier: MPL-2.0
/// @file DiligentRenderBackendQualityGpuTests.cpp
/// @brief GPU tests for render quality presets: what each level draws,
///        switching levels at run time and the device report.

#include "DiligentGpuTestFixture.h"

#include <array>
#include <cmath>
#include <cstdlib>

using namespace SagaEngine::Render::Backend;
using namespace SagaEngine::Render::Scene;
namespace EngineRender = SagaEngine::Render;
namespace Quality = SagaEngine::Render::Quality;
using Quality::RenderQualityPreset;

namespace
{

constexpr SagaTests::Render::Rgba8 kClear{0u, 0u, 0u, 255u};

constexpr std::array kPresets{
    RenderQualityPreset::Low,
    RenderQualityPreset::Medium,
    RenderQualityPreset::High,
    RenderQualityPreset::Ultra,
};

} // namespace

class DiligentQualityGPU : public DiligentGPU
{
protected:
    void SetUp() override
    {
        DiligentGPU::SetUp();
        m_Mesh = m_Backend.CreateMesh(SagaTests::Render::BuildQuadMeshAsset(1.0f, 0.0f));
        m_Material = CreateSolidMaterial(501u,
                                         {220u, 220u, 220u, 255u},
                                         &m_Texture,
                                         EngineRender::OpaqueShadingModel::LitDiffuse);
    }

    void TearDown() override
    {
        m_Backend.DestroyMaterial(m_Material);
        m_Backend.DestroyTexture(m_Texture);
        m_Backend.DestroyMesh(m_Mesh);
        DiligentGPU::TearDown();
    }

    /// A lit, shadowed, tone-mapped quad: the view a game sends every frame.
    [[nodiscard]] RenderView MakeGameView()
    {
        auto view = MakeSingleDrawView(m_Mesh, m_Material);
        view.lighting.directionalEnabled = true;
        view.lighting.shadowsEnabled = true;
        view.lighting.directional.direction = {0.2f, -0.3f, -1.0f};
        view.environment.post.toneMapper = ToneMapper::Aces;
        return view;
    }

    RenderFrameCapture RenderAt(RenderQualityPreset preset)
    {
        m_Backend.SetQualitySettings(Quality::MakeRenderQualitySettings(preset));
        return RenderAndCapture(SagaTests::Render::MakeCamera(), MakeGameView());
    }

    EngineRender::World::MeshId m_Mesh = EngineRender::World::MeshId::kInvalid;
    EngineRender::World::MaterialId m_Material = EngineRender::World::MaterialId::kInvalid;
    EngineRender::TextureHandle m_Texture = EngineRender::TextureHandle::kInvalid;
};

TEST_F(DiligentQualityGPU, EveryPresetDrawsTheSceneWithItsOwnCosts)
{
    for (const auto preset : kPresets)
    {
        SCOPED_TRACE(static_cast<int>(preset));
        const auto expected = Quality::MakeRenderQualitySettings(preset);
        const auto capture = RenderAt(preset);
        const auto diag = m_Backend.LastFrameDiagnostics();

        EXPECT_EQ(diag.toneMapPassExecuted, 1u);
        EXPECT_GT(SagaTests::Render::CountPixelsNotNear(capture, kClear, 8), 0u);

        if (expected.shadows.enabled)
        {
            EXPECT_EQ(diag.shadowPassExecuted, 1u);
            EXPECT_EQ(diag.shadowCameraFitted, 1u);
            EXPECT_EQ(diag.shadowMapWidth, expected.shadows.resolution);
            EXPECT_EQ(diag.shadowCascades, expected.shadows.cascades);
        }
        else
        {
            EXPECT_EQ(diag.shadowPassExecuted, 0u);
            EXPECT_EQ(diag.shadowPassDrawCalls, 0u);
            EXPECT_EQ(diag.shadowMapWidth, 0u);
            EXPECT_EQ(diag.shadowCascades, 0u);
        }

        const auto scaled = [&](std::uint32_t size) {
            return static_cast<std::uint32_t>(
                std::lround(static_cast<float>(size) * expected.resolution.renderScale));
        };
        EXPECT_EQ(diag.sceneTargetWidth, scaled(kWidth));
        EXPECT_EQ(diag.sceneTargetHeight, scaled(kHeight));
        // The tone-map pass always writes the full back buffer.
        EXPECT_EQ(capture.width, kWidth);
        EXPECT_EQ(capture.height, kHeight);
    }
}

TEST_F(DiligentQualityGPU, SwitchingPresetsFreesAndRebuildsTheShadowMap)
{
    (void)RenderAt(RenderQualityPreset::Ultra);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().shadowResourceCreationCount, 1u);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().shadowMapWidth, 2048u);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().shadowCascades, 4u);

    // Low turns shadows off and gives the map's memory back.
    (void)RenderAt(RenderQualityPreset::Low);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().shadowPassExecuted, 0u);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().shadowMapWidth, 0u);

    // Back on, the map is built fresh at the new size.
    (void)RenderAt(RenderQualityPreset::High);
    const auto diag = m_Backend.LastFrameDiagnostics();
    EXPECT_EQ(diag.shadowCascades, 3u);
    EXPECT_EQ(diag.shadowResourceCreationCount, 1u);
    EXPECT_EQ(diag.shadowResourceRecreationCount, 0u);
    EXPECT_EQ(diag.shadowMapWidth, 2048u);
    EXPECT_EQ(diag.shadowPassExecuted, 1u);

    // The same preset again reuses the map.
    (void)RenderAt(RenderQualityPreset::High);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().shadowResourceCreationCount, 0u);
}

TEST_F(DiligentQualityGPU, ShadowMapLargerThanTheDeviceAllowsIsClampedAndReported)
{
    auto settings = Quality::MakeRenderQualitySettings(RenderQualityPreset::Ultra);
    settings.shadows.resolution = 1u << 20u;
    m_Backend.SetQualitySettings(settings);

    const auto report = m_Backend.QualityReport();
    EXPECT_EQ(report.requested.shadows.resolution, 1u << 20u);
    EXPECT_LE(report.applied.shadows.resolution, Quality::kMaxShadowResolution);
    EXPECT_TRUE(report.adjustments & Quality::kShadowResolutionClamped);
    // Ultra's four cascades share the memory budget: 4096 each.
    EXPECT_EQ(report.applied.shadows.resolution, 4096u);
    EXPECT_TRUE(report.adjustments & Quality::kShadowMemoryBudgetClamped);

    (void)RenderAndCapture(SagaTests::Render::MakeCamera(), MakeGameView());
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().shadowMapWidth, report.applied.shadows.resolution);
}

TEST_F(DiligentQualityGPU, ReportNamesTheDeviceAndItsRecommendedPreset)
{
    const auto report = m_Backend.QualityReport();
    EXPECT_TRUE(report.supported);
    EXPECT_EQ(report.recommended, Quality::RecommendRenderQualityPreset(report.adapter));
    // The recommendation is only a starting point: nothing is applied from it.
    EXPECT_EQ(report.applied.preset, RenderQualityPreset::High);
    EXPECT_EQ(report.adjustments, Quality::kRenderQualityUnchanged);
}

TEST_F(DiligentQualityGPU, LowerRenderScaleKeepsTheFraming)
{
    const auto full = RenderAt(RenderQualityPreset::High);
    const auto fullBounds = SagaTests::Render::FindNonClearBounds(full, kClear, 8);

    auto scaledSettings = Quality::MakeRenderQualitySettings(RenderQualityPreset::High);
    scaledSettings.resolution.renderScale = Quality::kMinRenderScale;
    m_Backend.SetQualitySettings(scaledSettings);
    const auto scaled = RenderAndCapture(SagaTests::Render::MakeCamera(), MakeGameView());
    const auto scaledBounds = SagaTests::Render::FindNonClearBounds(scaled, kClear, 8);

    ASSERT_TRUE(fullBounds.valid);
    ASSERT_TRUE(scaledBounds.valid);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().sceneTargetWidth, kWidth / 2u);
    // Half resolution upscaled: the quad lands where it did, give or take
    // the texels lost to the coarser grid.
    constexpr int kSlack = 3;
    EXPECT_LE(std::abs(static_cast<int>(scaledBounds.minX) - static_cast<int>(fullBounds.minX)),
              kSlack);
    EXPECT_LE(std::abs(static_cast<int>(scaledBounds.maxX) - static_cast<int>(fullBounds.maxX)),
              kSlack);
    EXPECT_LE(std::abs(static_cast<int>(scaledBounds.minY) - static_cast<int>(fullBounds.minY)),
              kSlack);
    EXPECT_LE(std::abs(static_cast<int>(scaledBounds.maxY) - static_cast<int>(fullBounds.maxY)),
              kSlack);
}
