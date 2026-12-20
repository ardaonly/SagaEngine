// SPDX-License-Identifier: MPL-2.0
/// @file DiligentRenderBackendVolumetricFogGpuTests.cpp
/// @brief GPU tests for volumetric fog: which presets fill a grid and of
///        what size, that with nothing in the sun's way it looks like the
///        height fog, that a shadow darkens the fog under it, that glass is
///        fogged like the rest, and that turning it off draws the frame drawn
///        before it existed.

#include "DiligentGpuTestFixture.h"

#include "SagaEngine/Math/Quat.h"
#include "SagaEngine/Render/Scene/RenderEnvironmentPresets.h"

#include <array>
#include <cstdint>
#include <cstdlib>

using namespace SagaEngine::Render::Backend;
using namespace SagaEngine::Render::Scene;
namespace EngineRender = SagaEngine::Render;
namespace Math = SagaEngine::Math;
namespace Quality = SagaEngine::Render::Quality;
using Quality::RenderQualityPreset;

namespace
{

[[nodiscard]] Quality::RenderQualitySettings HighWithFog(bool volumetric)
{
    auto settings = Quality::MakeRenderQualitySettings(RenderQualityPreset::High);
    settings.volumetricFog.enabled = volumetric;
    // Frames are compared one with another, so nothing may carry over from
    // the frame before: temporal anti-aliasing would.
    settings.antiAliasing.mode = Quality::AntiAliasingMode::Smaa;
    return settings;
}

[[nodiscard]] bool SameFrame(const RenderFrameCapture& a, const RenderFrameCapture& b)
{
    return a.width == b.width && a.height == b.height && a.pixels == b.pixels;
}

[[nodiscard]] int Brightness(const SagaTests::Render::Rgba8& pixel)
{
    return int(pixel.r) + int(pixel.g) + int(pixel.b);
}

/// Standing a metre above the floor, looking level along -Z.
[[nodiscard]] Camera MakeLevelCamera(float aspect)
{
    Camera camera{};
    camera.position = {0.0f, 1.0f, 0.0f};
    camera.view = Math::Mat4::LookAtRH(camera.position, {0.0f, 1.0f, -10.0f}, {0.0f, 1.0f, 0.0f});
    camera.projection = Math::Mat4::PerspectiveRH_ZO(1.0472f, aspect, 0.1f, 300.0f);
    camera.RecomputeViewProj();
    camera.RecomputeFrustum();
    return camera;
}

} // namespace

class DiligentVolumetricFogGPU : public DiligentGPU
{
protected:
    void SetUp() override
    {
        DiligentGPU::SetUp();
        m_Floor = m_Backend.CreateMesh(SagaTests::Render::BuildQuadMeshAsset(200.0f, 0.0f));
        m_Cube = m_Backend.CreateMesh(SagaTests::Render::BuildIndexedCubeMeshAsset());
        m_Grey = CreateSolidMaterial(980u,
                                     {150u, 150u, 150u, 255u},
                                     &m_GreyTexture,
                                     EngineRender::OpaqueShadingModel::LitPBR);
    }

    void TearDown() override
    {
        if (m_Glass != EngineRender::World::MaterialId::kInvalid)
            m_Backend.DestroyMaterial(m_Glass);
        if (m_GlassTexture != EngineRender::TextureHandle::kInvalid)
            m_Backend.DestroyTexture(m_GlassTexture);
        m_Backend.DestroyMaterial(m_Grey);
        m_Backend.DestroyTexture(m_GreyTexture);
        m_Backend.DestroyMesh(m_Cube);
        m_Backend.DestroyMesh(m_Floor);
        DiligentGPU::TearDown();
    }

    /// A grey floor in even fog of `density` per metre under the sky, lit
    /// by a high sun that shines along -Z.
    [[nodiscard]] RenderView MakeView(float density) const
    {
        RenderView view{};
        DrawItem floor{};
        floor.mesh = m_Floor;
        floor.material = m_Grey;
        // The quad faces +Z; laid down it faces up.
        floor.model = Math::Mat4::FromQuat(
            Math::Quat::FromAxisAngle({1.0f, 0.0f, 0.0f}, -1.5707963f));
        view.drawItems.push_back(floor);
        view.lighting.directionalEnabled = true;
        view.lighting.shadowsEnabled = true;
        view.lighting.directional.direction = Math::Vec3{0.2f, -1.0f, -0.3f}.Normalized();
        view.environment = MakeOutdoorEnvironment();
        view.environment.fog.density = density;
        view.environment.fog.heightFalloff = 0.0f;
        view.environment.fog.startDistance = 0.0f;
        view.environment.fog.maxOpacity = 1.0f;
        view.environment.fog.anisotropy = 0.0f;
        view.environment.post.bloomIntensity = 0.0f;
        view.environment.post.exposureMode = ExposureMode::Manual;
        return view;
    }

    /// A wide roof 10 m up, over the fog the camera looks through.
    void AddRoof(RenderView& view) const
    {
        DrawItem roof{};
        roof.mesh = m_Cube;
        roof.material = m_Grey;
        roof.model = Math::Mat4::FromTranslation({0.0f, 10.25f, -40.0f}) *
                     Math::Mat4::FromScale({80.0f, 0.5f, 90.0f});
        view.drawItems.push_back(roof);
    }

    RenderFrameCapture RenderWith(const Quality::RenderQualitySettings& settings,
                                  const RenderView& view)
    {
        m_Backend.SetQualitySettings(settings);
        return RenderAndCapture(MakeLevelCamera(float(kWidth) / float(kHeight)), view);
    }

    [[nodiscard]] static SagaTests::Render::Rgba8 PixelOf(const RenderFrameCapture& capture,
                                                          Math::Vec3 world)
    {
        return SagaTests::Render::PixelSeenAt(capture,
                                              MakeLevelCamera(float(kWidth) / float(kHeight)),
                                              world);
    }

    EngineRender::World::MeshId m_Floor = EngineRender::World::MeshId::kInvalid;
    EngineRender::World::MeshId m_Cube = EngineRender::World::MeshId::kInvalid;
    EngineRender::World::MaterialId m_Grey = EngineRender::World::MaterialId::kInvalid;
    EngineRender::World::MaterialId m_Glass = EngineRender::World::MaterialId::kInvalid;
    EngineRender::TextureHandle m_GreyTexture = EngineRender::TextureHandle::kInvalid;
    EngineRender::TextureHandle m_GlassTexture = EngineRender::TextureHandle::kInvalid;
};

TEST_F(DiligentVolumetricFogGPU, EveryPresetButLowFillsItsGrid)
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
        const auto settings = Quality::MakeRenderQualitySettings(preset);
        (void)RenderWith(settings, MakeView(0.02f));
        const auto diag = m_Backend.LastFrameDiagnostics();
        const bool low = preset == RenderQualityPreset::Low;
        EXPECT_EQ(diag.volumetricFogPassExecuted, low ? 0u : 1u);
        EXPECT_EQ(diag.volumetricFogWidth, low ? 0u : settings.volumetricFog.width);
        EXPECT_EQ(diag.volumetricFogHeight, low ? 0u : settings.volumetricFog.height);
        EXPECT_EQ(diag.volumetricFogSlices, low ? 0u : settings.volumetricFog.slices);
    }
}

TEST_F(DiligentVolumetricFogGPU, WithNothingInTheSunsWayItLooksLikeTheHeightFog)
{
    const auto height = RenderWith(HighWithFog(false), MakeView(0.03f));
    const auto volumetric = RenderWith(HighWithFog(true), MakeView(0.03f));
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().volumetricFogPassExecuted, 1u);
    EXPECT_FALSE(SameFrame(height, volumetric));
    // The floor from close by out to the grid's reach.
    for (const float distance : {3.0f, 10.0f, 30.0f, 80.0f})
    {
        const Math::Vec3 floor{0.0f, 0.0f, -distance};
        const auto a = PixelOf(height, floor);
        const auto b = PixelOf(volumetric, floor);
        EXPECT_TRUE(SagaTests::Render::ColorNear(a, b, 6))
            << distance << " m: " << +a.r << "," << +a.g << "," << +a.b << " and " << +b.r << ","
            << +b.g << "," << +b.b;
    }
}

TEST_F(DiligentVolumetricFogGPU, AShadowDarkensTheFogUnderIt)
{
    auto open = MakeView(0.05f);
    auto roofed = MakeView(0.05f);
    AddRoof(roofed);
    const auto lit = RenderWith(HighWithFog(true), open);
    const auto shaded = RenderWith(HighWithFog(true), roofed);
    // Just above the horizon the camera looks under the roof, through the
    // fog the roof shades, at the same sky.
    const Math::Vec3 underTheRoof{0.0f, 3.0f, -60.0f};
    EXPECT_LT(Brightness(PixelOf(shaded, underTheRoof)) + 30,
              Brightness(PixelOf(lit, underTheRoof)));

    // The height fog takes no notice of the roof there.
    const auto heightOpen = RenderWith(HighWithFog(false), open);
    const auto heightRoofed = RenderWith(HighWithFog(false), roofed);
    EXPECT_TRUE(SagaTests::Render::ColorNear(
        PixelOf(heightRoofed, underTheRoof), PixelOf(heightOpen, underTheRoof), 2));
}

TEST_F(DiligentVolumetricFogGPU, GlassIsFoggedLikeEverythingElse)
{
    const auto red = SagaTests::Render::SolidTexturePixels({255u, 20u, 20u, 160u});
    m_GlassTexture = m_Backend.CreateTexture(1u, 1u, red.data());
    auto glass = SagaTests::Render::MakeMaterial(981u,
                                                 m_GlassTexture,
                                                 EngineRender::MaterialCullMode::None,
                                                 EngineRender::OpaqueShadingModel::Unlit);
    glass.renderQueue = EngineRender::MaterialRenderQueue::Transparent;
    m_Glass = m_Backend.CreateMaterial(glass);

    auto view = MakeView(0.08f);
    DrawItem pane{};
    pane.mesh = m_Cube;
    pane.material = m_Glass;
    pane.model = Math::Mat4::FromTranslation({0.0f, 3.0f, -50.0f}) *
                 Math::Mat4::FromScale({20.0f, 10.0f, 0.1f});
    view.drawItems.push_back(pane);
    const Math::Vec3 onThePane{0.0f, 3.0f, -49.9f};

    auto clear = view;
    clear.environment.fog.enabled = false;
    const auto unfogged = RenderWith(HighWithFog(true), clear);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().volumetricFogPassExecuted, 0u);
    EXPECT_TRUE(SagaTests::Render::IsDominantRed(PixelOf(unfogged, onThePane)));

    // Fifty metres of thick fog leave almost nothing of the red pane.
    const auto fogged = RenderWith(HighWithFog(true), view);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().volumetricFogPassExecuted, 1u);
    const auto pixel = PixelOf(fogged, onThePane);
    EXPECT_LT(std::abs(int(pixel.r) - int(pixel.g)), 20) << +pixel.r << "," << +pixel.g;
}

TEST_F(DiligentVolumetricFogGPU, SwitchingOffAndBackOnDrawsTheSameFrame)
{
    auto view = MakeView(0.03f);
    AddRoof(view);
    const auto first = RenderWith(HighWithFog(true), view);
    const auto off = RenderWith(HighWithFog(false), view);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().volumetricFogPassExecuted, 0u);
    const auto again = RenderWith(HighWithFog(true), view);
    EXPECT_TRUE(SameFrame(first, again));
    EXPECT_FALSE(SameFrame(first, off));
}

TEST_F(DiligentVolumetricFogGPU, NothingRunsWithoutToneMappingOrFog)
{
    auto unmapped = MakeView(0.03f);
    unmapped.environment.post.toneMapper = ToneMapper::None;
    (void)RenderWith(HighWithFog(true), unmapped);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().volumetricFogPassExecuted, 0u);

    auto clear = MakeView(0.03f);
    clear.environment.fog.enabled = false;
    (void)RenderWith(HighWithFog(true), clear);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().volumetricFogPassExecuted, 0u);
}
