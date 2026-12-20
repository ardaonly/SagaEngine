// SPDX-License-Identifier: MPL-2.0
/// @file DiligentRenderBackendContactShadowGpuTests.cpp
/// @brief GPU tests for contact shadows: which presets trace and at what
///        size, that a small box darkens the floor at its foot where the
///        shadow map is too coarse, that an open floor and faces turned to
///        the sun keep their light, and that turning them off draws the
///        frame drawn before they existed.

#include "DiligentGpuTestFixture.h"

#include "SagaEngine/Math/Quat.h"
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

/// High with one coarse cascade, so the map cannot draw a small box's
/// shadow at its foot.
[[nodiscard]] Quality::RenderQualitySettings CoarseMap(bool contactShadows)
{
    auto settings = Quality::MakeRenderQualitySettings(RenderQualityPreset::High);
    settings.shadows.resolution = 256;
    settings.shadows.maxDistance = 60.0f;
    settings.shadows.cascades = 1;
    settings.contactShadows.enabled = contactShadows;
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

/// Close to the box, looking down at its foot.
[[nodiscard]] Camera MakeCloseCamera(float aspect)
{
    Camera camera{};
    camera.position = {0.0f, 0.7f, 1.2f};
    camera.view = Math::Mat4::LookAtRH(camera.position, {0.0f, 0.05f, 0.0f}, {0.0f, 1.0f, 0.0f});
    camera.projection = Math::Mat4::PerspectiveRH_ZO(1.0472f, aspect, 0.1f, 100.0f);
    camera.RecomputeViewProj();
    camera.RecomputeFrustum();
    return camera;
}

} // namespace

class DiligentContactShadowGPU : public DiligentGPU
{
protected:
    void SetUp() override
    {
        DiligentGPU::SetUp();
        m_Floor = m_Backend.CreateMesh(SagaTests::Render::BuildQuadMeshAsset(10.0f, 0.0f));
        m_Cube = m_Backend.CreateMesh(SagaTests::Render::BuildIndexedCubeMeshAsset());
        m_FloorMaterial = CreateSolidMaterial(970u,
                                              {200u, 200u, 200u, 255u},
                                              &m_FloorTexture,
                                              EngineRender::OpaqueShadingModel::LitPBR);
        m_BoxMaterial = CreateSolidMaterial(
            971u, {60u, 90u, 200u, 255u}, &m_BoxTexture, EngineRender::OpaqueShadingModel::LitPBR);
    }

    void TearDown() override
    {
        m_Backend.DestroyMaterial(m_BoxMaterial);
        m_Backend.DestroyMaterial(m_FloorMaterial);
        m_Backend.DestroyTexture(m_BoxTexture);
        m_Backend.DestroyTexture(m_FloorTexture);
        m_Backend.DestroyMesh(m_Cube);
        m_Backend.DestroyMesh(m_Floor);
        DiligentGPU::TearDown();
    }

    /// A floor under the sky and, when `box` is set, a 0.2 m box standing
    /// on it. The sun shines from behind the box on the left, so its shadow
    /// falls towards the camera on the right.
    [[nodiscard]] RenderView MakeView(bool box) const
    {
        RenderView view{};
        DrawItem floor{};
        floor.mesh = m_Floor;
        floor.material = m_FloorMaterial;
        // The quad faces +Z; laid down it faces up.
        floor.model = Math::Mat4::FromQuat(
            Math::Quat::FromAxisAngle({1.0f, 0.0f, 0.0f}, -1.5707963f));
        view.drawItems.push_back(floor);
        if (box)
        {
            DrawItem cube{};
            cube.mesh = m_Cube;
            cube.material = m_BoxMaterial;
            cube.model = Math::Mat4::FromTranslation({0.0f, 0.1f, 0.0f}) *
                         Math::Mat4::FromScale({0.2f, 0.2f, 0.2f});
            view.drawItems.push_back(cube);
        }
        view.lighting.directionalEnabled = true;
        view.lighting.shadowsEnabled = true;
        view.lighting.directional.direction = Math::Vec3{0.5f, -0.6f, 0.4f}.Normalized();
        view.environment = MakeOutdoorEnvironment();
        view.environment.fog.enabled = false;
        view.environment.post.bloomIntensity = 0.0f;
        view.environment.post.exposureMode = ExposureMode::Manual;
        return view;
    }

    RenderFrameCapture RenderWith(const Quality::RenderQualitySettings& settings,
                                  const RenderView& view)
    {
        m_Backend.SetQualitySettings(settings);
        return RenderAndCapture(MakeCloseCamera(float(kWidth) / float(kHeight)), view);
    }

    /// The pixel where the camera sees `world`.
    [[nodiscard]] static SagaTests::Render::Rgba8 PixelOf(const RenderFrameCapture& capture,
                                                          Math::Vec3 world)
    {
        return SagaTests::Render::PixelSeenAt(capture,
                                              MakeCloseCamera(float(kWidth) / float(kHeight)),
                                              world);
    }

    EngineRender::World::MeshId m_Floor = EngineRender::World::MeshId::kInvalid;
    EngineRender::World::MeshId m_Cube = EngineRender::World::MeshId::kInvalid;
    EngineRender::World::MaterialId m_FloorMaterial = EngineRender::World::MaterialId::kInvalid;
    EngineRender::World::MaterialId m_BoxMaterial = EngineRender::World::MaterialId::kInvalid;
    EngineRender::TextureHandle m_FloorTexture = EngineRender::TextureHandle::kInvalid;
    EngineRender::TextureHandle m_BoxTexture = EngineRender::TextureHandle::kInvalid;
};

TEST_F(DiligentContactShadowGPU, EveryPresetButLowTracesAtItsSize)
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
        (void)RenderWith(Quality::MakeRenderQualitySettings(preset), MakeView(true));
        const auto diag = m_Backend.LastFrameDiagnostics();
        const bool low = preset == RenderQualityPreset::Low;
        EXPECT_EQ(diag.contactShadowPassExecuted, low ? 0u : 1u);
        const std::uint32_t divisor = preset == RenderQualityPreset::Medium ? 2u : 1u;
        EXPECT_EQ(diag.contactShadowWidth,
                  low ? 0u : (diag.sceneTargetWidth + divisor - 1u) / divisor);
        EXPECT_EQ(diag.contactShadowHeight,
                  low ? 0u : (diag.sceneTargetHeight + divisor - 1u) / divisor);
    }
}

TEST_F(DiligentContactShadowGPU, ASmallBoxDarkensTheFloorAtItsFootWhereTheMapIsTooCoarse)
{
    const auto without = RenderWith(CoarseMap(false), MakeView(true));
    const auto with = RenderWith(CoarseMap(true), MakeView(true));
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().contactShadowPassExecuted, 1u);

    // Just past the box's corner on the shadow side, and well away from it.
    const Math::Vec3 foot{0.13f, 0.0f, 0.12f};
    const Math::Vec3 open{-0.4f, 0.0f, 0.3f};
    EXPECT_LT(Brightness(PixelOf(with, foot)) + 60, Brightness(PixelOf(without, foot)));
    EXPECT_TRUE(SagaTests::Render::ColorNear(PixelOf(with, open), PixelOf(without, open), 1));
}

TEST_F(DiligentContactShadowGPU, AnOpenFloorKeepsItsFrame)
{
    const auto without = RenderWith(CoarseMap(false), MakeView(false));
    const auto with = RenderWith(CoarseMap(true), MakeView(false));
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().contactShadowPassExecuted, 1u);
    EXPECT_TRUE(SameFrame(without, with));
}

TEST_F(DiligentContactShadowGPU, FacesTurnedToTheSunKeepTheirLight)
{
    const auto without = RenderWith(CoarseMap(false), MakeView(true));
    const auto with = RenderWith(CoarseMap(true), MakeView(true));
    // The box's top and the face it turns to the camera both face the sun.
    for (const Math::Vec3 face : {Math::Vec3{0.0f, 0.2f, 0.0f}, Math::Vec3{0.0f, 0.1f, 0.1f}})
    {
        EXPECT_TRUE(SagaTests::Render::ColorNear(PixelOf(with, face), PixelOf(without, face), 1));
    }
}

TEST_F(DiligentContactShadowGPU, SwitchingOffAndBackOnDrawsTheSameFrame)
{
    const auto first = RenderWith(CoarseMap(true), MakeView(true));
    const auto off = RenderWith(CoarseMap(false), MakeView(true));
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().contactShadowPassExecuted, 0u);
    const auto again = RenderWith(CoarseMap(true), MakeView(true));
    EXPECT_TRUE(SameFrame(first, again));
    EXPECT_FALSE(SameFrame(first, off));
}

TEST_F(DiligentContactShadowGPU, NothingRunsWithoutToneMappingOrTheSunsShadow)
{
    auto unmapped = MakeView(true);
    unmapped.environment.post.toneMapper = ToneMapper::None;
    (void)RenderWith(CoarseMap(true), unmapped);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().contactShadowPassExecuted, 0u);

    auto unshadowed = MakeView(true);
    unshadowed.lighting.shadowsEnabled = false;
    (void)RenderWith(CoarseMap(true), unshadowed);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().contactShadowPassExecuted, 0u);
}
