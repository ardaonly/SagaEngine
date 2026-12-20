// SPDX-License-Identifier: MPL-2.0
/// @file DiligentRenderBackendLocalShadowGpuTests.cpp
/// @brief GPU tests for the shadows of local lights: a spot light's box
///        shades the floor below it, a point light shades every side, an
///        open floor keeps its light, the lights nearest the camera get the
///        layers when there are too few, and with the shadows off nothing
///        changes.

#include "DiligentGpuTestFixture.h"

#include <array>
#include <cmath>
#include <vector>

using namespace SagaEngine::Render::Backend;
using namespace SagaEngine::Render::Scene;
namespace EngineRender = SagaEngine::Render;
namespace Math = SagaEngine::Math;
namespace Quality = SagaEngine::Render::Quality;

namespace
{

/// The luminance where `world` lands on `capture`, or -1 off screen.
[[nodiscard]] float LuminanceAt(const RenderFrameCapture& capture,
                                const Camera& camera,
                                Math::Vec3 world)
{
    const auto clip = camera.viewProj.TransformPointHomogeneous(world);
    if (clip[3] <= 0.0f)
        return -1.0f;
    const float u = clip[0] / clip[3] * 0.5f + 0.5f;
    const float v = 0.5f - clip[1] / clip[3] * 0.5f;
    if (u < 0.0f || v < 0.0f || u >= 1.0f || v >= 1.0f)
        return -1.0f;
    return SagaTests::Render::Luminance(
        SagaTests::Render::PixelAt(capture,
                                   static_cast<std::uint32_t>(u * float(capture.width)),
                                   static_cast<std::uint32_t>(v * float(capture.height))));
}

[[nodiscard]] bool SameFrame(const RenderFrameCapture& a, const RenderFrameCapture& b)
{
    return a.width == b.width && a.height == b.height && a.pixels == b.pixels;
}

[[nodiscard]] Camera CameraAt(Math::Vec3 position, Math::Vec3 target)
{
    Camera camera{};
    camera.position = position;
    camera.view = Math::Mat4::LookAtRH(camera.position, target, {0.0f, 1.0f, 0.0f});
    camera.projection = Math::Mat4::PerspectiveRH_ZO(1.0472f, 4.0f / 3.0f, 0.1f, 100.0f);
    camera.RecomputeViewProj();
    camera.RecomputeFrustum();
    return camera;
}

[[nodiscard]] LocalLightData PointLight(Math::Vec3 position, float range, float intensity)
{
    LocalLightData light{};
    light.position = position;
    light.range = range;
    light.intensity = intensity;
    light.castsShadows = true;
    return light;
}

} // namespace

class DiligentLocalShadowGPU : public DiligentGPU
{
protected:
    void SetUp() override
    {
        DiligentGPU::SetUp();
        m_Cube = m_Backend.CreateMesh(SagaTests::Render::BuildIndexedCubeMeshAsset());
        m_Grey = CreateSolidMaterial(811u,
                                     {220u, 220u, 220u, 255u},
                                     &m_Texture,
                                     EngineRender::OpaqueShadingModel::LitDiffuse);
    }

    void TearDown() override
    {
        m_Backend.DestroyMaterial(m_Grey);
        m_Backend.DestroyTexture(m_Texture);
        m_Backend.DestroyMesh(m_Cube);
        DiligentGPU::TearDown();
    }

    /// A wide floor whose top is y = 0, lit only by the local lights, with
    /// shadows on.
    [[nodiscard]] RenderView FloorView() const
    {
        RenderView view{};
        AddBox(view, {0.0f, -0.5f, 0.0f}, {30.0f, 1.0f, 30.0f});
        view.lighting.ambient.intensity = 0.0f;
        view.lighting.shadowsEnabled = true;
        return view;
    }

    void AddBox(RenderView& view, Math::Vec3 centre, Math::Vec3 size) const
    {
        DrawItem box{};
        box.mesh = m_Cube;
        box.material = m_Grey;
        box.model = Math::Mat4::FromTranslation(centre) * Math::Mat4::FromScale(size);
        view.drawItems.push_back(box);
    }

    /// Renders `view` with `castsShadows` set as asked on all its lights.
    RenderFrameCapture RenderLights(const Camera& camera, RenderView view, bool castsShadows)
    {
        for (auto& light : view.lighting.localLights)
            light.castsShadows = castsShadows;
        return RenderAndCapture(camera, view);
    }

    EngineRender::World::MeshId m_Cube = EngineRender::World::MeshId::kInvalid;
    EngineRender::World::MaterialId m_Grey = EngineRender::World::MaterialId::kInvalid;
    EngineRender::TextureHandle m_Texture = EngineRender::TextureHandle::kInvalid;
};

TEST_F(DiligentLocalShadowGPU, ASpotLightsBoxShadesTheFloorBelowIt)
{
    auto view = FloorView();
    AddBox(view, {0.0f, 2.0f, 0.0f}, {0.8f, 0.2f, 0.8f});
    LocalLightData spot = PointLight({0.0f, 4.0f, 0.0f}, 10.0f, 12.0f);
    spot.type = LocalLightType::Spot;
    spot.direction = {0.0f, -1.0f, 0.0f};
    spot.innerConeCos = 0.85f;
    spot.outerConeCos = 0.75f;
    view.lighting.localLights.push_back(spot);
    const auto camera = CameraAt({0.0f, 7.0f, 7.0f}, {0.0f, 0.0f, 0.0f});

    const auto lit = RenderLights(camera, view, false);
    const auto shaded = RenderLights(camera, view, true);
    const auto diag = m_Backend.LastFrameDiagnostics();
    EXPECT_EQ(diag.localShadowPassExecuted, 1u);
    EXPECT_EQ(diag.localShadowLightsDrawn, 1u);
    EXPECT_EQ(diag.localShadowLayersDrawn, 1u);
    EXPECT_GT(diag.localShadowDrawCalls, 0u);

    // The box, half way down, throws a shadow twice its size: 1.6 m across.
    for (const Math::Vec3 under : {Math::Vec3{0.0f, 0.0f, 0.0f},
                                   Math::Vec3{0.5f, 0.0f, 0.0f},
                                   Math::Vec3{0.0f, 0.0f, -0.5f},
                                   Math::Vec3{-0.5f, 0.0f, 0.5f}})
    {
        const float before = LuminanceAt(lit, camera, under);
        const float after = LuminanceAt(shaded, camera, under);
        ASSERT_GT(before, 60.0f) << under.x << ", " << under.z;
        EXPECT_LT(after, 0.1f * before) << under.x << ", " << under.z;
    }
    // Past the shadow, inside the cone, the floor keeps its light.
    for (const Math::Vec3 open : {Math::Vec3{1.5f, 0.0f, 0.0f},
                                  Math::Vec3{-1.5f, 0.0f, 0.0f},
                                  Math::Vec3{0.0f, 0.0f, 1.5f},
                                  Math::Vec3{0.0f, 0.0f, -1.5f}})
    {
        const float before = LuminanceAt(lit, camera, open);
        const float after = LuminanceAt(shaded, camera, open);
        ASSERT_GT(before, 30.0f) << open.x << ", " << open.z;
        EXPECT_NEAR(after, before, 0.05f * before + 1.0f) << open.x << ", " << open.z;
    }
}

TEST_F(DiligentLocalShadowGPU, APointLightShadesEverySide)
{
    // Four posts around the light shade the floor beyond them in four
    // directions, and a tile below it shades the floor straight down.
    auto view = FloorView();
    const std::array<Math::Vec3, 4> ways{
        {{1.0f, 0.0f, 0.0f}, {-1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, -1.0f}}};
    for (const auto& way : ways)
        AddBox(view, {way.x * 1.2f, 0.4f, way.z * 1.2f}, {0.3f, 0.8f, 0.3f});
    AddBox(view, {0.0f, 0.45f, 0.0f}, {0.3f, 0.1f, 0.3f});
    view.lighting.localLights.push_back(PointLight({0.0f, 1.0f, 0.0f}, 6.0f, 10.0f));
    const auto camera = CameraAt({0.0f, 9.0f, 4.5f}, {0.0f, 0.0f, 0.0f});

    const auto lit = RenderLights(camera, view, false);
    const auto shaded = RenderLights(camera, view, true);
    const auto diag = m_Backend.LastFrameDiagnostics();
    EXPECT_EQ(diag.localShadowLightsDrawn, 1u);
    EXPECT_EQ(diag.localShadowLayersDrawn, 6u);

    const auto expectShaded = [&](Math::Vec3 at) {
        const float before = LuminanceAt(lit, camera, at);
        const float after = LuminanceAt(shaded, camera, at);
        ASSERT_GT(before, 20.0f) << at.x << ", " << at.z;
        EXPECT_LT(after, 0.15f * before) << at.x << ", " << at.z;
    };
    const auto expectOpen = [&](Math::Vec3 at) {
        const float before = LuminanceAt(lit, camera, at);
        const float after = LuminanceAt(shaded, camera, at);
        ASSERT_GT(before, 20.0f) << at.x << ", " << at.z;
        EXPECT_NEAR(after, before, 0.05f * before + 1.0f) << at.x << ", " << at.z;
    };
    for (const auto& way : ways)
    {
        expectShaded({way.x * 2.4f, 0.0f, way.z * 2.4f});
        // Beside the post's shadow, and between two sides of the light.
        expectOpen({way.x * 2.4f + way.z * 1.0f, 0.0f, way.z * 2.4f + way.x * 1.0f});
        expectOpen({way.x * 2.0f + way.z * 2.0f, 0.0f, way.z * 2.0f - way.x * 2.0f});
    }
    expectShaded({0.0f, 0.0f, 0.0f});
}

TEST_F(DiligentLocalShadowGPU, AnOpenFloorKeepsItsLight)
{
    // Grazing and steep light alike: nothing stands between the lights and
    // the floor, so no texel of it may shade itself.
    auto view = FloorView();
    view.lighting.localLights.push_back(PointLight({-3.0f, 0.4f, 0.0f}, 8.0f, 6.0f));
    LocalLightData spot = PointLight({3.0f, 0.6f, -2.0f}, 9.0f, 8.0f);
    spot.type = LocalLightType::Spot;
    spot.direction = Math::Vec3{-1.0f, -0.25f, 0.6f}.Normalized();
    spot.innerConeCos = 0.7f;
    spot.outerConeCos = 0.5f;
    view.lighting.localLights.push_back(spot);
    const auto camera = CameraAt({0.0f, 6.0f, 7.0f}, {0.0f, 0.0f, 0.0f});

    const auto lit = RenderLights(camera, view, false);
    const auto shaded = RenderLights(camera, view, true);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().localShadowLayersDrawn, 7u);
    int compared = 0;
    for (float z = -4.0f; z <= 3.0f; z += 0.25f)
    {
        for (float x = -6.0f; x <= 6.0f; x += 0.25f)
        {
            const float before = LuminanceAt(lit, camera, {x, 0.0f, z});
            if (before < 8.0f)
                continue;
            ++compared;
            EXPECT_NEAR(LuminanceAt(shaded, camera, {x, 0.0f, z}), before, 0.04f * before + 1.5f)
                << x << ", " << z;
        }
    }
    EXPECT_GT(compared, 400);
}

TEST_F(DiligentLocalShadowGPU, TheLightsNearestTheCameraGetTheLayers)
{
    auto settings = Quality::MakeRenderQualitySettings(Quality::RenderQualityPreset::High);
    settings.localShadows.layers = Quality::kMinLocalShadowLayers;
    m_Backend.SetQualitySettings(settings);

    // Room for one point light's six sides: the near light shades the floor
    // behind its post, the far one does not.
    auto view = FloorView();
    AddBox(view, {1.2f, 0.4f, 2.0f}, {0.3f, 0.8f, 0.3f});
    AddBox(view, {1.2f, 0.4f, -4.0f}, {0.3f, 0.8f, 0.3f});
    view.lighting.localLights.push_back(PointLight({0.0f, 1.0f, -4.0f}, 6.0f, 10.0f));
    view.lighting.localLights.push_back(PointLight({0.0f, 1.0f, 2.0f}, 6.0f, 10.0f));
    const auto camera = CameraAt({0.0f, 8.0f, 7.0f}, {0.0f, 0.0f, -1.0f});

    const auto lit = RenderLights(camera, view, false);
    const auto shaded = RenderLights(camera, view, true);
    const auto diag = m_Backend.LastFrameDiagnostics();
    EXPECT_EQ(diag.localShadowLightsDrawn, 1u);
    EXPECT_EQ(diag.localShadowLightsDropped, 1u);
    EXPECT_EQ(diag.localShadowLayersDrawn, 6u);

    // Behind the near post only the near light is cut off; behind the far
    // one the far light still shines.
    const Math::Vec3 behindNear{2.4f, 0.0f, 2.0f};
    const Math::Vec3 behindFar{2.4f, 0.0f, -4.0f};
    EXPECT_LT(LuminanceAt(shaded, camera, behindNear), 0.7f * LuminanceAt(lit, camera, behindNear));
    EXPECT_NEAR(LuminanceAt(shaded, camera, behindFar),
                LuminanceAt(lit, camera, behindFar),
                0.05f * LuminanceAt(lit, camera, behindFar) + 1.0f);
}

TEST_F(DiligentLocalShadowGPU, ALightTheViewCannotSeeTakesNoLayer)
{
    auto view = FloorView();
    AddBox(view, {0.0f, 2.0f, 0.0f}, {0.8f, 0.2f, 0.8f});
    view.lighting.localLights.push_back(PointLight({0.0f, 1.0f, 0.0f}, 4.0f, 6.0f));
    // Far behind the camera, out of reach of all it sees.
    view.lighting.localLights.push_back(PointLight({0.0f, 3.0f, 40.0f}, 4.0f, 6.0f));
    (void)RenderAndCapture(CameraAt({0.0f, 7.0f, 7.0f}, {0.0f, 0.0f, 0.0f}), view);
    const auto diag = m_Backend.LastFrameDiagnostics();
    EXPECT_EQ(diag.localShadowLightsDrawn, 1u);
    EXPECT_EQ(diag.localShadowLightsDropped, 0u);
    EXPECT_EQ(diag.localShadowLayersDrawn, 6u);
}

TEST_F(DiligentLocalShadowGPU, WithTheShadowsOffNothingChanges)
{
    auto view = FloorView();
    AddBox(view, {0.0f, 2.0f, 0.0f}, {0.8f, 0.2f, 0.8f});
    view.lighting.localLights.push_back(PointLight({0.0f, 4.0f, 0.0f}, 10.0f, 12.0f));
    const auto camera = CameraAt({0.0f, 7.0f, 7.0f}, {0.0f, 0.0f, 0.0f});
    const auto without = RenderLights(camera, view, false);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().localShadowPassExecuted, 0u);

    // The view's shadows off.
    auto unshadowed = view;
    unshadowed.lighting.shadowsEnabled = false;
    EXPECT_TRUE(SameFrame(RenderLights(camera, unshadowed, true), without));
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().localShadowPassExecuted, 0u);

    // The quality's local shadows off.
    auto settings = Quality::MakeRenderQualitySettings(Quality::RenderQualityPreset::High);
    settings.localShadows.enabled = false;
    m_Backend.SetQualitySettings(settings);
    EXPECT_TRUE(SameFrame(RenderLights(camera, view, true), without));
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().localShadowPassExecuted, 0u);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().localShadowLightsDrawn, 0u);
}
