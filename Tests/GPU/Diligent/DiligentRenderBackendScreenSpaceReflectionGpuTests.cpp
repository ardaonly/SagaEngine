// SPDX-License-Identifier: MPL-2.0
/// @file DiligentRenderBackendScreenSpaceReflectionGpuTests.cpp
/// @brief GPU tests for screen-space reflections: which presets have the
///        opaque pass write their inputs, and that writing them leaves the
///        frame as it was.

#include "DiligentGpuTestFixture.h"

#include "SagaEngine/Render/Scene/RenderEnvironmentPresets.h"

#include <array>
#include <cstdint>

using namespace SagaEngine::Render::Backend;
using namespace SagaEngine::Render::Scene;
namespace EngineRender = SagaEngine::Render;
namespace Math = SagaEngine::Math;
namespace Quality = SagaEngine::Render::Quality;
using Quality::RenderQualityPreset;

namespace
{

[[nodiscard]] Quality::RenderQualitySettings HighWithReflections(bool enabled)
{
    auto settings = Quality::MakeRenderQualitySettings(RenderQualityPreset::High);
    settings.screenSpaceReflections.enabled = enabled;
    return settings;
}

[[nodiscard]] bool SameFrame(const RenderFrameCapture& a, const RenderFrameCapture& b)
{
    return a.width == b.width && a.height == b.height && a.pixels == b.pixels;
}

} // namespace

class DiligentScreenSpaceReflectionGPU : public DiligentGPU
{
protected:
    void SetUp() override
    {
        DiligentGPU::SetUp();
        m_Quad = m_Backend.CreateMesh(SagaTests::Render::BuildQuadMeshAsset(10.0f, -1.0f));
        m_Cube = m_Backend.CreateMesh(SagaTests::Render::BuildIndexedCubeMeshAsset());

        const auto grey = SagaTests::Render::SolidTexturePixels({180u, 180u, 180u, 255u});
        m_FloorTexture = m_Backend.CreateTexture(1u, 1u, grey.data());
        auto floor = SagaTests::Render::MakeMaterial(951u,
                                                     m_FloorTexture,
                                                     EngineRender::MaterialCullMode::None,
                                                     EngineRender::OpaqueShadingModel::LitPBR);
        floor.metallic = 1.0f;
        floor.roughness = 0.1f;
        m_Floor = m_Backend.CreateMaterial(floor);
        m_Box = CreateSolidMaterial(
            952u, {200u, 40u, 40u, 255u}, &m_BoxTexture, EngineRender::OpaqueShadingModel::LitPBR);
    }

    void TearDown() override
    {
        m_Backend.DestroyMaterial(m_Box);
        m_Backend.DestroyMaterial(m_Floor);
        m_Backend.DestroyTexture(m_BoxTexture);
        m_Backend.DestroyTexture(m_FloorTexture);
        m_Backend.DestroyMesh(m_Cube);
        m_Backend.DestroyMesh(m_Quad);
        DiligentGPU::TearDown();
    }

    /// A smooth metal wall behind a red cube, under a sky with fog and a
    /// sun, so every input has something to hold.
    [[nodiscard]] RenderView MakeView() const
    {
        RenderView view{};
        DrawItem wall{};
        wall.mesh = m_Quad;
        wall.material = m_Floor;
        view.drawItems.push_back(wall);
        DrawItem cube{};
        cube.mesh = m_Cube;
        cube.material = m_Box;
        cube.model = Math::Mat4::FromTranslation({0.0f, 0.0f, 0.5f}) *
                     Math::Mat4::FromScale({0.5f, 0.5f, 0.5f});
        view.drawItems.push_back(cube);
        view.lighting.directionalEnabled = true;
        view.lighting.directional.direction = {-0.4f, -0.6f, -0.7f};
        view.environment = MakeOutdoorEnvironment();
        view.environment.fog.startDistance = 0.0f;
        view.environment.fog.density = 0.05f;
        view.environment.post.exposureMode = ExposureMode::Manual;
        return view;
    }

    RenderFrameCapture RenderWith(const Quality::RenderQualitySettings& settings,
                                  const RenderView& view)
    {
        m_Backend.SetQualitySettings(settings);
        return RenderAndCapture(SagaTests::Render::MakeCamera(), view);
    }

    EngineRender::World::MeshId m_Quad = EngineRender::World::MeshId::kInvalid;
    EngineRender::World::MeshId m_Cube = EngineRender::World::MeshId::kInvalid;
    EngineRender::World::MaterialId m_Floor = EngineRender::World::MaterialId::kInvalid;
    EngineRender::World::MaterialId m_Box = EngineRender::World::MaterialId::kInvalid;
    EngineRender::TextureHandle m_FloorTexture = EngineRender::TextureHandle::kInvalid;
    EngineRender::TextureHandle m_BoxTexture = EngineRender::TextureHandle::kInvalid;
};

TEST_F(DiligentScreenSpaceReflectionGPU, EveryPresetButLowWritesItsInputs)
{
    constexpr std::array kPresets{
        RenderQualityPreset::Low,
        RenderQualityPreset::Medium,
        RenderQualityPreset::High,
        RenderQualityPreset::Ultra,
    };
    for (const auto preset : kPresets)
    {
        SCOPED_TRACE(static_cast<int>(preset));
        (void)RenderWith(Quality::MakeRenderQualitySettings(preset), MakeView());
        EXPECT_EQ(m_Backend.LastFrameDiagnostics().reflectionInputsWritten,
                  preset == RenderQualityPreset::Low ? 0u : 1u);
    }
}

TEST_F(DiligentScreenSpaceReflectionGPU, WritingTheInputsLeavesTheFrameAsItWas)
{
    const auto without = RenderWith(HighWithReflections(false), MakeView());
    const auto with = RenderWith(HighWithReflections(true), MakeView());
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().reflectionInputsWritten, 1u);
    EXPECT_TRUE(SameFrame(without, with));
}

TEST_F(DiligentScreenSpaceReflectionGPU, WithoutToneMappingNothingIsWritten)
{
    auto view = MakeView();
    view.environment.post.toneMapper = ToneMapper::None;
    (void)RenderWith(HighWithReflections(true), view);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().reflectionInputsWritten, 0u);
}
