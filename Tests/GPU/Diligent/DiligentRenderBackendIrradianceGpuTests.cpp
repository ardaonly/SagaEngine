// SPDX-License-Identifier: MPL-2.0
/// @file DiligentRenderBackendIrradianceGpuTests.cpp
/// @brief GPU tests for the irradiance volume: a red floor in the sun
///        tints a wall beside it, a roof's shadow darkens the light bounced
///        under it, the probes are drawn a few each frame and the new set is
///        read only once it is done, and outside the box, or with the volume
///        off, the frame stays as it was.

#include "DiligentGpuTestFixture.h"

#include <cstdint>
#include <vector>

using namespace SagaEngine::Render::Backend;
using namespace SagaEngine::Render::Scene;
namespace EngineRender = SagaEngine::Render;
namespace Math = SagaEngine::Math;
namespace Quality = SagaEngine::Render::Quality;

namespace
{

using SagaTests::Render::PixelSeenAt;
using SagaTests::Render::Rgba8;

[[nodiscard]] Camera LookingAt(Math::Vec3 from, Math::Vec3 to)
{
    Camera camera{};
    camera.position = from;
    camera.view = Math::Mat4::LookAtRH(from, to, {0.0f, 1.0f, 0.0f});
    camera.projection = Math::Mat4::PerspectiveRH_ZO(0.9f, 4.0f / 3.0f, 0.1f, 80.0f);
    camera.RecomputeViewProj();
    camera.RecomputeFrustum();
    return camera;
}

[[nodiscard]] bool SamePixels(const RenderFrameCapture& a, const RenderFrameCapture& b)
{
    return a.width == b.width && a.height == b.height && a.pixels == b.pixels;
}

[[nodiscard]] int Red(Rgba8 pixel)
{
    return pixel.r;
}

[[nodiscard]] int Green(Rgba8 pixel)
{
    return pixel.g;
}

} // namespace

class DiligentIrradianceGPU : public DiligentGPU
{
protected:
    void SetUp() override
    {
        DiligentGPU::SetUp();
        m_Cube = m_Backend.CreateMesh(SagaTests::Render::BuildIndexedCubeMeshAsset());
        m_White = CreateSolidMaterial(821u,
                                      {230u, 230u, 230u, 255u},
                                      &m_WhiteTexture,
                                      EngineRender::OpaqueShadingModel::LitDiffuse);
        m_Red = CreateSolidMaterial(822u,
                                    {230u, 20u, 20u, 255u},
                                    &m_RedTexture,
                                    EngineRender::OpaqueShadingModel::LitDiffuse);
        UseProbes(4u, 64u);
    }

    void TearDown() override
    {
        m_Backend.DestroyMaterial(m_White);
        m_Backend.DestroyMaterial(m_Red);
        m_Backend.DestroyTexture(m_WhiteTexture);
        m_Backend.DestroyTexture(m_RedTexture);
        m_Backend.DestroyMesh(m_Cube);
        DiligentGPU::TearDown();
    }

    void UseProbes(std::uint32_t probes, std::uint32_t probesPerFrame, bool sunShadows = true)
    {
        auto settings = Quality::MakeRenderQualitySettings(Quality::RenderQualityPreset::High);
        settings.indirectLight.probes = probes;
        settings.indirectLight.probesPerFrame = probesPerFrame;
        settings.shadows.enabled = sunShadows;
        m_Backend.SetQualitySettings(settings);
    }

    void AddBox(RenderView& view,
                EngineRender::World::MaterialId material,
                Math::Vec3 centre,
                Math::Vec3 size) const
    {
        DrawItem box{};
        box.mesh = m_Cube;
        box.material = material;
        box.model = Math::Mat4::FromTranslation(centre) * Math::Mat4::FromScale(size);
        view.drawItems.push_back(box);
        view.probeDrawItems.push_back(box);
    }

    /// Sun straight down, so vertical faces take only ambient light, and a
    /// dim white ambient in place of a sky.
    [[nodiscard]] static RenderView SunlitView()
    {
        RenderView view{};
        view.lighting.directionalEnabled = true;
        view.lighting.shadowsEnabled = true;
        view.lighting.directional.direction = {0.0f, -1.0f, 0.0f};
        view.lighting.directional.intensity = 1.0f;
        view.lighting.ambient.color = {1.0f, 1.0f, 1.0f};
        view.lighting.ambient.intensity = 0.15f;
        return view;
    }

    static void AddVolume(RenderView& view, Math::Vec3 boxMin, Math::Vec3 boxMax)
    {
        view.environment.irradiance.enabled = true;
        view.environment.irradiance.boxMin = boxMin;
        view.environment.irradiance.boxMax = boxMax;
        view.environment.irradiance.blendDistance = 0.5f;
    }

    /// Renders `view` until a set of probes is finished, at most `frames`
    /// times, and returns the last frame.
    RenderFrameCapture RenderUntilFilled(const Camera& camera,
                                         const RenderView& view,
                                         int frames = 40)
    {
        RenderFrameCapture capture{};
        for (int frame = 0; frame < frames; ++frame)
        {
            capture = RenderAndCapture(camera, view);
            if (m_Backend.LastFrameDiagnostics().irradianceVolumeUpdates > 0u)
                return RenderAndCapture(camera, view);
        }
        ADD_FAILURE() << "the probes were never finished";
        return capture;
    }

    EngineRender::World::MeshId m_Cube = EngineRender::World::MeshId::kInvalid;
    EngineRender::World::MaterialId m_White = EngineRender::World::MaterialId::kInvalid;
    EngineRender::World::MaterialId m_Red = EngineRender::World::MaterialId::kInvalid;
    EngineRender::TextureHandle m_WhiteTexture = EngineRender::TextureHandle::kInvalid;
    EngineRender::TextureHandle m_RedTexture = EngineRender::TextureHandle::kInvalid;
};

TEST_F(DiligentIrradianceGPU, ARedFloorInTheSunTintsTheWallBesideIt)
{
    auto view = SunlitView();
    AddBox(view, m_Red, {0.0f, -0.5f, 0.0f}, {16.0f, 1.0f, 16.0f});
    AddBox(view, m_White, {0.0f, 1.5f, -1.0f}, {6.0f, 3.0f, 0.2f});
    // A white block in the air: its underside faces the red floor.
    AddBox(view, m_White, {2.0f, 2.4f, 1.5f}, {0.8f, 0.8f, 0.8f});
    const auto camera = LookingAt({0.0f, 1.5f, 5.0f}, {0.0f, 1.0f, -1.0f});
    const Math::Vec3 onWall{0.0f, 0.6f, -0.9f};

    const auto plain = RenderAndCapture(camera, view);
    AddVolume(view, {-4.0f, 0.1f, -4.0f}, {4.0f, 3.0f, 4.0f});
    const auto bounced = RenderUntilFilled(camera, view);
    const auto diag = m_Backend.LastFrameDiagnostics();
    EXPECT_EQ(diag.irradianceVolumeRead, 1u);
    EXPECT_EQ(diag.irradianceProbesDrawn, 0u);

    // The wall faces sideways to the sun: only ambient light reaches it.
    // Plain, that is the white ambient; with the probes, mostly the red
    // floor's light.
    const Rgba8 before = PixelSeenAt(plain, camera, onWall);
    const Rgba8 after = PixelSeenAt(bounced, camera, onWall);
    EXPECT_LE(std::abs(Red(before) - Green(before)), 4) << int(before.r) << " " << int(before.g);
    EXPECT_GT(Red(after) - Green(after), 25) << int(after.r) << " " << int(after.g);
    EXPECT_GT(Red(after), Red(before) + 15);
    // The light leans the way it came from: the block's underside, facing
    // the floor, takes more of its red than its front, which faces along it.
    const Rgba8 under = PixelSeenAt(bounced, camera, {2.0f, 2.0f, 1.5f});
    const Rgba8 front = PixelSeenAt(bounced, camera, {2.0f, 2.4f, 1.9f});
    EXPECT_GT(Red(under) - Green(under), Red(front) - Green(front) + 10)
        << int(under.r) << " " << int(under.g) << " / " << int(front.r) << " " << int(front.g);
    // The floor in the sun keeps its own light.
    const Rgba8 floorBefore = PixelSeenAt(plain, camera, {0.0f, 0.0f, 2.0f});
    const Rgba8 floorAfter = PixelSeenAt(bounced, camera, {0.0f, 0.0f, 2.0f});
    EXPECT_NEAR(Red(floorAfter), Red(floorBefore), 12);
}

TEST_F(DiligentIrradianceGPU, ARoofsShadowDarkensTheLightBouncedUnderIt)
{
    // A white room open on every side under a wide roof: with the sun's
    // shadow the floor under the roof is dark, so little light bounces onto
    // the wall below it. Without sun shadows the floor under the roof is
    // lit and the wall gets much more.
    auto view = SunlitView();
    view.lighting.ambient.intensity = 0.02f;
    AddBox(view, m_White, {0.0f, -0.5f, 0.0f}, {30.0f, 1.0f, 30.0f});
    AddBox(view, m_White, {0.0f, 3.1f, 0.0f}, {12.0f, 0.2f, 12.0f});
    AddBox(view, m_White, {0.0f, 1.5f, -1.0f}, {4.0f, 3.0f, 0.2f});
    AddVolume(view, {-4.0f, 0.1f, -4.0f}, {4.0f, 2.9f, 4.0f});
    const auto camera = LookingAt({0.0f, 1.5f, 3.5f}, {0.0f, 1.2f, -1.0f});
    const Math::Vec3 onWall{0.0f, 1.0f, -0.9f};

    const auto shaded = RenderUntilFilled(camera, view);
    EXPECT_GT(m_Backend.LastFrameDiagnostics().irradianceVolumeRead, 0u);
    UseProbes(4u, 64u, false);
    const auto open = RenderUntilFilled(camera, view);

    const float inShadow = SagaTests::Render::Luminance(PixelSeenAt(shaded, camera, onWall));
    const float inLight = SagaTests::Render::Luminance(PixelSeenAt(open, camera, onWall));
    EXPECT_GT(inLight, 20.0f);
    EXPECT_LT(inShadow, 0.6f * inLight) << inShadow << " vs " << inLight;
}

TEST_F(DiligentIrradianceGPU, ProbesAreDrawnAFewEachFrameAndReadOnceDone)
{
    UseProbes(4u, 16u);
    auto view = SunlitView();
    AddBox(view, m_Red, {0.0f, -0.5f, 0.0f}, {16.0f, 1.0f, 16.0f});
    AddBox(view, m_White, {0.0f, 1.5f, -1.0f}, {6.0f, 3.0f, 0.2f});
    const auto camera = LookingAt({0.0f, 1.5f, 5.0f}, {0.0f, 1.0f, -1.0f});
    const auto plain = RenderAndCapture(camera, view);

    // A 4 x 4 x 4 grid at 16 probes a frame takes four frames.
    AddVolume(view, {-4.0f, 0.1f, -4.0f}, {4.0f, 8.1f, 4.0f});
    for (int frame = 0; frame < 3; ++frame)
    {
        const auto capture = RenderAndCapture(camera, view);
        const auto diag = m_Backend.LastFrameDiagnostics();
        EXPECT_EQ(diag.irradianceProbesDrawn, 16u);
        EXPECT_EQ(diag.irradianceVolumeUpdates, 0u);
        EXPECT_EQ(diag.irradianceVolumeRead, 0u);
        EXPECT_TRUE(SamePixels(capture, plain)) << "frame " << frame;
    }
    const auto done = RenderAndCapture(camera, view);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().irradianceVolumeUpdates, 1u);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().irradianceVolumeRead, 1u);
    EXPECT_FALSE(SamePixels(done, plain));

    // Nothing changed: no probe is drawn again.
    const auto still = RenderAndCapture(camera, view);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().irradianceProbesDrawn, 0u);
    EXPECT_TRUE(SamePixels(still, done));

    // A new revision draws them again, while the finished set stays in use.
    ++view.environment.irradiance.revision;
    const auto redrawing = RenderAndCapture(camera, view);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().irradianceProbesDrawn, 16u);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().irradianceVolumeRead, 1u);
    EXPECT_TRUE(SamePixels(redrawing, done));

    // So does a light that changes.
    view.lighting.directional.intensity = 2.0f;
    (void)RenderAndCapture(camera, view);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().irradianceProbesDrawn, 16u);
}

TEST_F(DiligentIrradianceGPU, LightThatNeverStandsStillStillShows)
{
    UseProbes(4u, 16u);
    auto view = SunlitView();
    AddBox(view, m_Red, {0.0f, -0.5f, 0.0f}, {16.0f, 1.0f, 16.0f});
    AddVolume(view, {-4.0f, 0.1f, -4.0f}, {4.0f, 8.1f, 4.0f});
    const auto camera = LookingAt({0.0f, 1.5f, 5.0f}, {0.0f, 1.0f, -1.0f});

    // The sun changes on every frame; each set of four frames is finished.
    std::uint32_t updates = 0;
    for (int frame = 0; frame < 8; ++frame)
    {
        view.lighting.directional.intensity += 0.1f;
        (void)RenderAndCapture(camera, view);
        updates += static_cast<std::uint32_t>(m_Backend.LastFrameDiagnostics().irradianceVolumeUpdates);
    }
    EXPECT_EQ(updates, 2u);

    // A view that raises the revision itself is not drawn again for light.
    view.environment.irradiance.followsLight = false;
    for (int frame = 0; frame < 8; ++frame) (void)RenderAndCapture(camera, view);
    view.lighting.directional.intensity += 1.0f;
    (void)RenderAndCapture(camera, view);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().irradianceProbesDrawn, 0u);
    ++view.environment.irradiance.revision;
    (void)RenderAndCapture(camera, view);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().irradianceProbesDrawn, 16u);
}

TEST_F(DiligentIrradianceGPU, OutsideTheBoxOrWithTheVolumeOffNothingChanges)
{
    auto view = SunlitView();
    AddBox(view, m_Red, {0.0f, -0.5f, 0.0f}, {40.0f, 1.0f, 40.0f});
    AddBox(view, m_White, {0.0f, 1.5f, -1.0f}, {6.0f, 3.0f, 0.2f});
    AddBox(view, m_White, {12.0f, 1.5f, -1.0f}, {6.0f, 3.0f, 0.2f});
    const auto camera = LookingAt({6.0f, 2.0f, 9.0f}, {6.0f, 1.0f, -1.0f});
    const auto plain = RenderAndCapture(camera, view);

    // Far past the blend distance, the second wall keeps its plain light.
    AddVolume(view, {-4.0f, 0.1f, -4.0f}, {4.0f, 3.0f, 4.0f});
    const auto bounced = RenderUntilFilled(camera, view);
    const Math::Vec3 farWall{11.0f, 1.0f, -0.9f};
    const Rgba8 before = PixelSeenAt(plain, camera, farWall);
    const Rgba8 after = PixelSeenAt(bounced, camera, farWall);
    EXPECT_EQ(before.r, after.r);
    EXPECT_EQ(before.g, after.g);
    EXPECT_EQ(before.b, after.b);
    EXPECT_NE(Red(PixelSeenAt(bounced, camera, {1.0f, 1.0f, -0.9f})),
              Red(PixelSeenAt(plain, camera, {1.0f, 1.0f, -0.9f})));

    // With the quality's indirect light off, the frame is the plain one.
    auto settings = Quality::MakeRenderQualitySettings(Quality::RenderQualityPreset::High);
    settings.indirectLight.enabled = false;
    m_Backend.SetQualitySettings(settings);
    EXPECT_TRUE(SamePixels(RenderAndCapture(camera, view), plain));
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().irradianceProbesDrawn, 0u);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().irradianceVolumeRead, 0u);
}
