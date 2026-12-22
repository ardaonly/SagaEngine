// SPDX-License-Identifier: MPL-2.0
/// @file DiligentRenderBackendAmbientOcclusionGpuTests.cpp
/// @brief GPU tests for GTAO: which presets run it and at what size, that a
///        wall's foot is darker than the open wall, that only the light from
///        the sky darkens, and that the depth prepass leaves no holes, cut-out
///        ones included.

#include "DiligentGpuTestFixture.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

using namespace SagaEngine::Render::Backend;
using namespace SagaEngine::Render::Scene;
namespace EngineRender = SagaEngine::Render;
namespace Quality = SagaEngine::Render::Quality;
using Quality::RenderQualityPreset;
using SagaEngine::Math::Mat4;
using SagaEngine::Math::Vec3;

namespace
{

struct Pixel
{
    std::uint32_t x = 0;
    std::uint32_t y = 0;
};

/// Looks down at the corner where the floor meets the wall.
[[nodiscard]] Camera MakeCornerCamera()
{
    Camera camera{};
    camera.position = {0.0f, 1.5f, 4.0f};
    camera.view = Mat4::LookAtRH(camera.position, {0.0f, 0.5f, 0.0f}, {0.0f, 1.0f, 0.0f});
    camera.projection = Mat4::PerspectiveRH_ZO(1.0472f, 4.0f / 3.0f, 0.1f, 100.0f);
    camera.RecomputeViewProj();
    camera.RecomputeFrustum();
    return camera;
}

/// Where `world` lands on a `width` x `height` frame seen from `camera`.
[[nodiscard]] Pixel Project(const Camera& camera,
                            const Vec3& world,
                            std::uint32_t width,
                            std::uint32_t height)
{
    const auto clip = camera.viewProj.TransformPointHomogeneous(world);
    const float x = clip[0] / clip[3];
    const float y = clip[1] / clip[3];
    return {static_cast<std::uint32_t>((x * 0.5f + 0.5f) * static_cast<float>(width)),
            static_cast<std::uint32_t>((0.5f - y * 0.5f) * static_cast<float>(height))};
}

[[nodiscard]] Quality::RenderQualitySettings HighWithAo(bool enabled)
{
    auto settings = Quality::MakeRenderQualitySettings(RenderQualityPreset::High);
    settings.ambientOcclusion.enabled = enabled;
    // Frames are compared one with another, so nothing may carry over from
    // the frame before: temporal anti-aliasing would.
    settings.antiAliasing.mode = Quality::AntiAliasingMode::Smaa;
    return settings;
}

[[nodiscard]] std::uint32_t CountDiffering(const RenderFrameCapture& a,
                                           const RenderFrameCapture& b,
                                           int tolerance)
{
    std::uint32_t differing = 0;
    for (std::uint32_t y = 0; y < a.height; ++y)
    {
        for (std::uint32_t x = 0; x < a.width; ++x)
        {
            if (!SagaTests::Render::ColorNear(SagaTests::Render::PixelAt(a, x, y),
                                              SagaTests::Render::PixelAt(b, x, y),
                                              tolerance))
                ++differing;
        }
    }
    return differing;
}

} // namespace

class DiligentAmbientOcclusionGPU : public DiligentGPU
{
protected:
    void SetUp() override
    {
        DiligentGPU::SetUp();
        m_Cube = m_Backend.CreateMesh(SagaTests::Render::BuildIndexedCubeMeshAsset());
        m_Lit = CreateSolidMaterial(701u,
                                    {230u, 230u, 230u, 255u},
                                    &m_LitTexture,
                                    EngineRender::OpaqueShadingModel::LitDiffuse);
        m_Unlit = CreateSolidMaterial(702u, {200u, 120u, 60u, 255u}, &m_UnlitTexture);
    }

    void TearDown() override
    {
        m_Backend.DestroyMaterial(m_Lit);
        m_Backend.DestroyMaterial(m_Unlit);
        m_Backend.DestroyTexture(m_LitTexture);
        m_Backend.DestroyTexture(m_UnlitTexture);
        m_Backend.DestroyMesh(m_Cube);
        DiligentGPU::TearDown();
    }

    /// A floor whose top is y = 0 and a wall whose face is z = 0, lit only
    /// by a flat ambient light unless the test adds a sun.
    [[nodiscard]] RenderView MakeCornerView(EngineRender::World::MaterialId material) const
    {
        RenderView view{};
        DrawItem floor{};
        floor.mesh = m_Cube;
        floor.material = material;
        floor.model = Mat4::FromTranslation({0.0f, -0.5f, 0.0f}) *
                      Mat4::FromScale({8.0f, 1.0f, 8.0f});
        view.drawItems.push_back(floor);
        DrawItem wall = floor;
        wall.model = Mat4::FromTranslation({0.0f, 2.0f, -0.5f}) *
                     Mat4::FromScale({8.0f, 4.0f, 1.0f});
        view.drawItems.push_back(wall);
        view.lighting.ambient.color = {1.0f, 1.0f, 1.0f};
        view.lighting.ambient.intensity = 0.6f;
        view.environment.post.toneMapper = ToneMapper::Aces;
        return view;
    }

    RenderFrameCapture RenderWith(const Quality::RenderQualitySettings& settings,
                                  const RenderView& view)
    {
        m_Backend.SetQualitySettings(settings);
        return RenderAndCapture(MakeCornerCamera(), view);
    }

    [[nodiscard]] Pixel At(const Vec3& world) const
    {
        return Project(MakeCornerCamera(), world, kWidth, kHeight);
    }

    [[nodiscard]] static float Brightness(const RenderFrameCapture& capture, Pixel pixel)
    {
        return SagaTests::Render::AverageRegionLuminance(capture, pixel.x, pixel.y, 1u);
    }

    EngineRender::World::MeshId m_Cube = EngineRender::World::MeshId::kInvalid;
    EngineRender::World::MaterialId m_Lit = EngineRender::World::MaterialId::kInvalid;
    EngineRender::World::MaterialId m_Unlit = EngineRender::World::MaterialId::kInvalid;
    EngineRender::TextureHandle m_LitTexture = EngineRender::TextureHandle::kInvalid;
    EngineRender::TextureHandle m_UnlitTexture = EngineRender::TextureHandle::kInvalid;
};

TEST_F(DiligentAmbientOcclusionGPU, EveryPresetButLowRunsItAtItsSize)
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
        (void)RenderWith(Quality::MakeRenderQualitySettings(preset), MakeCornerView(m_Lit));
        const auto diag = m_Backend.LastFrameDiagnostics();
        if (preset == RenderQualityPreset::Low)
        {
            EXPECT_EQ(diag.ambientOcclusionPassExecuted, 0u);
            EXPECT_EQ(diag.depthPrepassDrawCalls, 0u);
            continue;
        }
        EXPECT_EQ(diag.ambientOcclusionPassExecuted, 1u);
        // The floor and the wall are one mesh with one material, side by
        // side, so each pass draws them in one call.
        EXPECT_EQ(diag.depthPrepassDrawCalls, 1u);
        EXPECT_EQ(diag.mainPassDrawCalls, 1u);
        // Medium searches at half the scene's size in each direction.
        const std::uint32_t divisor = preset == RenderQualityPreset::Medium ? 2u : 1u;
        EXPECT_EQ(diag.ambientOcclusionWidth, (diag.sceneTargetWidth + divisor - 1u) / divisor);
        EXPECT_EQ(diag.ambientOcclusionHeight, (diag.sceneTargetHeight + divisor - 1u) / divisor);
    }
}

TEST_F(DiligentAmbientOcclusionGPU, TheWallsFootIsDarkerThanTheOpenWall)
{
    const auto off = RenderWith(HighWithAo(false), MakeCornerView(m_Lit));
    const auto on = RenderWith(HighWithAo(true), MakeCornerView(m_Lit));
    ASSERT_EQ(m_Backend.LastFrameDiagnostics().ambientOcclusionPassExecuted, 1u);

    const auto foot = At({0.0f, 0.01f, 0.01f});
    const auto openWall = At({0.0f, 1.8f, 0.0f});
    const auto openFloor = At({0.0f, 0.0f, 2.0f});
    EXPECT_LT(Brightness(on, foot), Brightness(off, foot) * 0.9f);
    EXPECT_GT(Brightness(on, openWall), Brightness(off, openWall) * 0.95f);
    EXPECT_GT(Brightness(on, openFloor), Brightness(off, openFloor) * 0.95f);
}

TEST_F(DiligentAmbientOcclusionGPU, HalfResolutionStillDarkensTheFoot)
{
    auto settings = HighWithAo(true);
    settings.ambientOcclusion.halfResolution = true;
    const auto off = RenderWith(HighWithAo(false), MakeCornerView(m_Lit));
    const auto half = RenderWith(settings, MakeCornerView(m_Lit));
    const auto diag = m_Backend.LastFrameDiagnostics();
    EXPECT_EQ(diag.ambientOcclusionWidth, (diag.sceneTargetWidth + 1u) / 2u);

    const auto foot = At({0.0f, 0.01f, 0.01f});
    EXPECT_LT(Brightness(half, foot), Brightness(off, foot) * 0.9f);
}

TEST_F(DiligentAmbientOcclusionGPU, SunlightIsNotDarkened)
{
    // With the ambient light off, everything on screen is the sun's: the
    // frame must not change at all.
    auto view = MakeCornerView(m_Lit);
    view.lighting.ambient.intensity = 0.0f;
    view.lighting.directionalEnabled = true;
    view.lighting.directional.direction = {0.3f, -1.0f, -0.4f};
    view.lighting.directional.intensity = 2.0f;
    const auto off = RenderWith(HighWithAo(false), view);
    const auto on = RenderWith(HighWithAo(true), view);
    ASSERT_EQ(m_Backend.LastFrameDiagnostics().ambientOcclusionPassExecuted, 1u);
    EXPECT_EQ(CountDiffering(off, on, 0), 0u);
}

TEST_F(DiligentAmbientOcclusionGPU, TheDepthPrepassLeavesNoHoles)
{
    // Unlit surfaces take no ambient light, so ambient occlusion changes
    // nothing on them; only a depth the opaque draws miss could.
    const auto off = RenderWith(HighWithAo(false), MakeCornerView(m_Unlit));
    const auto on = RenderWith(HighWithAo(true), MakeCornerView(m_Unlit));
    // The floor and the wall go in one instanced call in both passes.
    ASSERT_EQ(m_Backend.LastFrameDiagnostics().depthPrepassDrawCalls, 1u);
    ASSERT_GE(m_Backend.LastFrameDiagnostics().instancedDrawCalls, 2u);
    EXPECT_EQ(CountDiffering(off, on, 0), 0u);
}

TEST_F(DiligentAmbientOcclusionGPU, AlphaTestedHolesStayOpen)
{
    // A cut-out screen in front of the corner: its holes must show the
    // corner behind, so the prepass must drop the texels the scene drops.
    const auto pixels = SagaTests::Render::CheckerTexturePixels({40u, 200u, 90u, 255u},
                                                                {0u, 0u, 0u, 0u});
    const auto texture = m_Backend.CreateTexture(2u, 2u, pixels.data());
    auto runtime = SagaTests::Render::MakeMaterial(703u, texture);
    runtime.renderQueue = EngineRender::MaterialRenderQueue::AlphaTest;
    const auto cutOut = m_Backend.CreateMaterial(runtime);

    auto view = MakeCornerView(m_Unlit);
    DrawItem screen{};
    screen.mesh = m_Cube;
    screen.material = cutOut;
    screen.model = Mat4::FromTranslation({0.0f, 0.6f, 1.5f}) * Mat4::FromScale({1.5f, 1.0f, 0.05f});
    view.drawItems.push_back(screen);

    const auto off = RenderWith(HighWithAo(false), view);
    const auto on = RenderWith(HighWithAo(true), view);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().depthPrepassDrawCalls, 2u);
    EXPECT_EQ(CountDiffering(off, on, 0), 0u);

    m_Backend.DestroyMaterial(cutOut);
    m_Backend.DestroyTexture(texture);
}

TEST_F(DiligentAmbientOcclusionGPU, SwitchingOffAndBackOnDrawsTheSameFrame)
{
    const auto first = RenderWith(HighWithAo(true), MakeCornerView(m_Lit));
    (void)RenderWith(HighWithAo(false), MakeCornerView(m_Lit));
    const auto diag = m_Backend.LastFrameDiagnostics();
    EXPECT_EQ(diag.ambientOcclusionPassExecuted, 0u);
    EXPECT_EQ(diag.depthPrepassDrawCalls, 0u);

    // Off gives GTAO's objects back; turning it on again rebuilds them.
    const auto again = RenderWith(HighWithAo(true), MakeCornerView(m_Lit));
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().ambientOcclusionPassExecuted, 1u);
    EXPECT_EQ(CountDiffering(first, again, 0), 0u);
}

TEST_F(DiligentAmbientOcclusionGPU, UnderTemporalAntiAliasingItsNoiseAveragesOut)
{
    // GTAO searches a few directions per pixel, turned by a pattern that
    // leaves grain. Under temporal anti-aliasing the pattern turns every
    // frame and the frames are blended, so the grain fades while the
    // darkening at the wall's foot stays.
    const auto view = MakeCornerView(m_Lit);
    const auto single = RenderWith(HighWithAo(true), view);
    auto temporal = HighWithAo(true);
    temporal.antiAliasing.mode = Quality::AntiAliasingMode::Taa;
    for (int frame = 0; frame < 23; ++frame)
        (void)RenderWith(temporal, view);
    const auto settled = RenderWith(temporal, view);
    ASSERT_EQ(m_Backend.LastFrameDiagnostics().temporalAAPassExecuted, 1u);

    // Grain: how far each pixel differs from its four neighbours, over the
    // floor just in front of the wall, where the occlusion is strongest.
    const auto grain = [this](const RenderFrameCapture& capture) {
        const auto low = At({-1.5f, 0.0f, 0.6f});
        const auto high = At({1.5f, 0.0f, 0.05f});
        float sum = 0.0f;
        std::uint32_t pixels = 0;
        const auto luma = [&capture](std::uint32_t x, std::uint32_t y) {
            return SagaTests::Render::Luminance(SagaTests::Render::PixelAt(capture, x, y));
        };
        for (std::uint32_t y = std::min(low.y, high.y) + 1u; y + 1u < std::max(low.y, high.y); ++y)
        {
            for (std::uint32_t x = std::min(low.x, high.x) + 1u; x + 1u < std::max(low.x, high.x);
                 ++x)
            {
                sum += std::abs(4.0f * luma(x, y) - luma(x - 1u, y) - luma(x + 1u, y) -
                                luma(x, y - 1u) - luma(x, y + 1u));
                ++pixels;
            }
        }
        return pixels > 0u ? sum / static_cast<float>(pixels) : 0.0f;
    };
    const float before = grain(single);
    const float after = grain(settled);
    // A pattern that stayed put would be sharpened, not averaged.
    EXPECT_LT(after, before * 0.95f) << "single frame " << before << ", settled " << after;
    const auto foot = At({0.0f, 0.01f, 0.01f});
    EXPECT_NEAR(Brightness(settled, foot), Brightness(single, foot), 4.0f);
}

TEST_F(DiligentAmbientOcclusionGPU, WithoutToneMappingItDoesNotRun)
{
    // GTAO reads the offscreen depth, which only the tone-mapped path has.
    auto view = MakeCornerView(m_Lit);
    view.environment.post.toneMapper = ToneMapper::None;
    (void)RenderWith(HighWithAo(true), view);
    const auto diag = m_Backend.LastFrameDiagnostics();
    EXPECT_EQ(diag.ambientOcclusionPassExecuted, 0u);
    EXPECT_EQ(diag.depthPrepassDrawCalls, 0u);
}
