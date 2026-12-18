// SPDX-License-Identifier: MPL-2.0
/// @file DiligentRenderBackendReflectionGpuTests.cpp
/// @brief GPU tests for light from the sky: the environment maps follow the
///        sky and the quality, and a mirror shows the sky it faces.

#include "DiligentGpuTestFixture.h"

#include "SagaEngine/Math/Quat.h"

#include <cmath>

using namespace SagaEngine::Render::Backend;
using namespace SagaEngine::Render::Scene;
namespace EngineRender = SagaEngine::Render;
namespace Math = SagaEngine::Math;
namespace Quality = SagaEngine::Render::Quality;

namespace
{

constexpr float kDegrees = 3.14159265f / 180.0f;

/// A sky whose three bands are easy to tell apart.
void UseBandedSky(RenderView& view)
{
    view.environment.sky.enabled = true;
    view.environment.sky.zenithColor = {0.10f, 0.20f, 0.90f};
    view.environment.sky.horizonColor = {0.20f, 0.80f, 0.20f};
    view.environment.sky.groundColor = {0.90f, 0.15f, 0.10f};
}

[[nodiscard]] Math::Mat4 Turned(const Math::Vec3& axis, float degrees)
{
    return Math::Mat4::FromQuat(Math::Quat::FromAxisAngle(axis, degrees * kDegrees));
}

[[nodiscard]] SagaTests::Render::Rgba8 Center(const RenderFrameCapture& capture)
{
    return SagaTests::Render::PixelAt(capture, capture.width / 2u, capture.height / 2u);
}

} // namespace

class DiligentReflectionGPU : public DiligentGPU
{
protected:
    void SetUp() override
    {
        DiligentGPU::SetUp();
        m_Mesh = m_Backend.CreateMesh(SagaTests::Render::BuildQuadMeshAsset(1.0f, 0.0f));
        const auto pixels = SagaTests::Render::SolidTexturePixels({255u, 255u, 255u, 255u});
        m_Texture = m_Backend.CreateTexture(1u, 1u, pixels.data());
        auto runtime = SagaTests::Render::MakeMaterial(520u,
                                                       m_Texture,
                                                       EngineRender::MaterialCullMode::None,
                                                       EngineRender::OpaqueShadingModel::LitPBR);
        runtime.metallic = 1.0f;
        runtime.roughness = 0.0f;
        m_Mirror = m_Backend.CreateMaterial(runtime);
        ASSERT_NE(m_Mirror, EngineRender::World::MaterialId::kInvalid);
    }

    void TearDown() override
    {
        m_Backend.DestroyMaterial(m_Mirror);
        m_Backend.DestroyTexture(m_Texture);
        m_Backend.DestroyMesh(m_Mesh);
        DiligentGPU::TearDown();
    }

    [[nodiscard]] RenderView MirrorView(const Math::Mat4& model = Math::Mat4::Identity())
    {
        auto view = MakeSingleDrawView(m_Mesh, m_Mirror, model);
        UseBandedSky(view);
        view.lighting.ambient.intensity = 0.0f;
        return view;
    }

    void SetEnvironmentSize(std::uint32_t size)
    {
        auto quality = Quality::MakeRenderQualitySettings(Quality::RenderQualityPreset::High);
        quality.reflections.environmentSize = size;
        m_Backend.SetQualitySettings(quality);
    }

    EngineRender::World::MeshId m_Mesh = EngineRender::World::MeshId::kInvalid;
    EngineRender::TextureHandle m_Texture = EngineRender::TextureHandle::kInvalid;
    EngineRender::World::MaterialId m_Mirror = EngineRender::World::MaterialId::kInvalid;
};

TEST_F(DiligentReflectionGPU, MapsAreDrawnAgainOnlyWhenTheSkyChanges)
{
    const auto camera = SagaTests::Render::MakeCamera();
    auto view = MirrorView();

    (void)RenderAndCapture(camera, view);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().environmentMapUpdates, 1u);
    (void)RenderAndCapture(camera, view);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().environmentMapUpdates, 0u);

    view.environment.sky.zenithColor = {0.3f, 0.3f, 0.9f};
    (void)RenderAndCapture(camera, view);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().environmentMapUpdates, 1u);

    view.lighting.directionalEnabled = true;
    view.lighting.directional.direction = {0.3f, -1.0f, 0.2f};
    (void)RenderAndCapture(camera, view);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().environmentMapUpdates, 1u);

    SetEnvironmentSize(128u);
    (void)RenderAndCapture(camera, view);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().environmentMapUpdates, 1u);

    SetEnvironmentSize(0u);
    (void)RenderAndCapture(camera, view);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().environmentMapUpdates, 0u);
}

TEST_F(DiligentReflectionGPU, WithoutASkyNothingIsDrawn)
{
    auto view = MirrorView();
    view.environment.sky.enabled = false;
    (void)RenderAndCapture(SagaTests::Render::MakeCamera(), view);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().environmentMapUpdates, 0u);
}

TEST_F(DiligentReflectionGPU, AMirrorShowsTheSameSkyWithAndWithoutTheMaps)
{
    // Without the maps a mirror reads the sky straight from its gradient,
    // so both must agree in every direction the mirror is turned to.
    const auto camera = SagaTests::Render::MakeCamera();
    const Math::Mat4 turns[] = {
        Math::Mat4::Identity(),
        Turned({1.0f, 0.0f, 0.0f}, -30.0f),
        Turned({1.0f, 0.0f, 0.0f}, 30.0f),
        Turned({0.0f, 1.0f, 0.0f}, 35.0f),
        Turned({0.0f, 1.0f, 0.0f}, -35.0f),
    };
    for (std::size_t i = 0; i < std::size(turns); ++i)
    {
        const auto view = MirrorView(turns[i]);
        SetEnvironmentSize(256u);
        const auto withMaps = Center(RenderAndCapture(camera, view));
        // Turning reflections off frees the maps, so each turn draws them anew.
        EXPECT_EQ(m_Backend.LastFrameDiagnostics().environmentMapUpdates, 1u);
        SetEnvironmentSize(0u);
        const auto gradient = Center(RenderAndCapture(camera, view));
        EXPECT_TRUE(SagaTests::Render::ColorNear(withMaps, gradient, 10u))
            << "turn " << i << ": maps " << int(withMaps.r) << "," << int(withMaps.g) << ","
            << int(withMaps.b) << " gradient " << int(gradient.r) << "," << int(gradient.g) << ","
            << int(gradient.b);
    }
}

TEST_F(DiligentReflectionGPU, AMirrorTurnedUpShowsTheZenithAndTurnedDownTheGround)
{
    const auto camera = SagaTests::Render::MakeCamera();
    const auto up = Center(
        RenderAndCapture(camera, MirrorView(Turned({1.0f, 0.0f, 0.0f}, -30.0f))));
    const auto down = Center(
        RenderAndCapture(camera, MirrorView(Turned({1.0f, 0.0f, 0.0f}, 30.0f))));
    EXPECT_GT(up.b, up.r);
    EXPECT_GT(up.b, up.g);
    EXPECT_GT(down.r, down.b);
    EXPECT_GT(down.r, down.g);
}

TEST_F(DiligentReflectionGPU, AMirrorFacingTheSunShowsItsGlow)
{
    const auto camera = SagaTests::Render::MakeCamera();
    // The sun sits low in the +X sky; a mirror turned towards it reflects
    // the glow around it, one turned away does not.
    auto toward = MirrorView(Turned({0.0f, 1.0f, 0.0f}, 40.0f));
    toward.lighting.directionalEnabled = true;
    toward.lighting.directional.direction = {-1.0f, -0.05f, 0.0f};
    toward.lighting.directional.intensity = 4.0f;
    auto away = toward;
    away.drawItems[0].model = Turned({0.0f, 1.0f, 0.0f}, -40.0f);

    const auto lit = SagaTests::Render::AverageRegionLuminance(
        RenderAndCapture(camera, toward), kWidth / 2u, kHeight / 2u, 6u);
    const auto dark = SagaTests::Render::AverageRegionLuminance(
        RenderAndCapture(camera, away), kWidth / 2u, kHeight / 2u, 6u);
    EXPECT_GT(lit, dark + 20.0f);
}

TEST_F(DiligentReflectionGPU, RoughSurfacesReadBlurredLight)
{
    // A rough metal reads the sky averaged over a wide lobe, so turning it
    // between the zenith and the ground changes it far less than a mirror.
    auto runtime = SagaTests::Render::MakeMaterial(521u,
                                                   m_Texture,
                                                   EngineRender::MaterialCullMode::None,
                                                   EngineRender::OpaqueShadingModel::LitPBR);
    runtime.metallic = 1.0f;
    runtime.roughness = 0.9f;
    const auto rough = m_Backend.CreateMaterial(runtime);
    const auto camera = SagaTests::Render::MakeCamera();
    const auto spread = [&](EngineRender::World::MaterialId material) {
        auto up = MirrorView(Turned({1.0f, 0.0f, 0.0f}, -30.0f));
        auto down = MirrorView(Turned({1.0f, 0.0f, 0.0f}, 30.0f));
        up.drawItems[0].material = material;
        down.drawItems[0].material = material;
        const auto a = Center(RenderAndCapture(camera, up));
        const auto b = Center(RenderAndCapture(camera, down));
        return std::abs(int(a.b) - int(b.b)) + std::abs(int(a.r) - int(b.r));
    };
    EXPECT_LT(spread(rough) * 2, spread(m_Mirror));
    m_Backend.DestroyMaterial(rough);
}
