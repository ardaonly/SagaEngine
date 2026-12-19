// SPDX-License-Identifier: MPL-2.0
/// @file DiligentRenderBackendAutoExposureGpuTests.cpp
/// @brief GPU tests for auto exposure: when it runs, that a dark and a
///        bright scene both move to middle grey, that the limits and the
///        compensation set the exact exposure, that it eases at its speeds
///        and lands on the limit, and that manual exposure is unchanged.

#include "DiligentGpuTestFixture.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

using namespace SagaEngine::Render::Backend;
using namespace SagaEngine::Render::Scene;
namespace EngineRender = SagaEngine::Render;

namespace
{

constexpr int kTolerance = 2;
constexpr float kMiddleGrey = 0.18f;
constexpr float kFrameSeconds = 0.1f;

[[nodiscard]] SagaTests::Render::Rgba8 Centre(const RenderFrameCapture& capture)
{
    return SagaTests::Render::PixelAt(capture, capture.width / 2u, capture.height / 2u);
}

[[nodiscard]] bool SameFrame(const RenderFrameCapture& a,
                             const RenderFrameCapture& b,
                             int tolerance)
{
    for (std::uint32_t y = 0; y < a.height; y += 7u)
    {
        for (std::uint32_t x = 0; x < a.width; x += 7u)
        {
            if (!SagaTests::Render::ColorNear(SagaTests::Render::PixelAt(a, x, y),
                                              SagaTests::Render::PixelAt(b, x, y),
                                              tolerance))
                return false;
        }
    }
    return true;
}

/// The manual exposure auto exposure gives when it has adapted to
/// `adaptedEv100`: middle grey over that brightness, times the compensation.
[[nodiscard]] float ExposureAt(float adaptedEv100, float compensation = 0.0f)
{
    return kMiddleGrey * std::exp2(compensation) / std::exp2(adaptedEv100 - 3.0f);
}

} // namespace

class DiligentAutoExposureGPU : public DiligentGPU
{
protected:
    void SetUp() override
    {
        DiligentGPU::SetUp();
        m_Quad = m_Backend.CreateMesh(SagaTests::Render::BuildQuadMeshAsset(10.0f, -1.0f));
        m_Dark = CreateSolidMaterial(901u, {12u, 12u, 12u, 255u}, &m_DarkTexture);

        // An unlit black wall that gives off light eight times brighter than
        // white.
        const auto pixels = SagaTests::Render::SolidTexturePixels({0u, 0u, 0u, 255u});
        m_BrightTexture = m_Backend.CreateTexture(1u, 1u, pixels.data());
        auto bright = SagaTests::Render::MakeMaterial(902u, m_BrightTexture);
        bright.emissive = {1.0f, 1.0f, 1.0f, 8.0f};
        m_Bright = m_Backend.CreateMaterial(bright);
    }

    void TearDown() override
    {
        m_Backend.DestroyMaterial(m_Bright);
        m_Backend.DestroyMaterial(m_Dark);
        m_Backend.DestroyTexture(m_BrightTexture);
        m_Backend.DestroyTexture(m_DarkTexture);
        m_Backend.DestroyMesh(m_Quad);
        DiligentGPU::TearDown();
    }

    /// A wall that fills the frame, dark or bright.
    [[nodiscard]] RenderView MakeWall(bool bright, ExposureMode mode) const
    {
        RenderView view{};
        DrawItem wall{};
        wall.mesh = m_Quad;
        wall.material = bright ? m_Bright : m_Dark;
        view.drawItems.push_back(wall);
        view.environment.post.toneMapper = ToneMapper::Aces;
        view.environment.post.exposureMode = mode;
        return view;
    }

    /// The same wall with limits that both walls lie outside: the dark one
    /// below 2 EV, the bright one above 4 EV, so the exposure is known.
    [[nodiscard]] RenderView MakeLimitedWall(bool bright) const
    {
        auto view = MakeWall(bright, ExposureMode::Auto);
        view.environment.post.autoExposureMinEv = 2.0f;
        view.environment.post.autoExposureMaxEv = 4.0f;
        return view;
    }

    [[nodiscard]] RenderView MakeManualWall(bool bright, float exposure) const
    {
        auto view = MakeWall(bright, ExposureMode::Manual);
        view.environment.post.exposure = exposure;
        return view;
    }

    RenderFrameCapture Render(const RenderView& view)
    {
        return RenderAndCapture(SagaTests::Render::MakeCamera(), view);
    }

    EngineRender::World::MeshId m_Quad = EngineRender::World::MeshId::kInvalid;
    EngineRender::World::MaterialId m_Dark = EngineRender::World::MaterialId::kInvalid;
    EngineRender::World::MaterialId m_Bright = EngineRender::World::MaterialId::kInvalid;
    EngineRender::TextureHandle m_DarkTexture = EngineRender::TextureHandle::kInvalid;
    EngineRender::TextureHandle m_BrightTexture = EngineRender::TextureHandle::kInvalid;
};

TEST_F(DiligentAutoExposureGPU, RunsOnlyInAutoModeWithAToneMapper)
{
    (void)Render(MakeWall(false, ExposureMode::Auto));
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().autoExposurePassExecuted, 1u);

    (void)Render(MakeWall(false, ExposureMode::Manual));
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().autoExposurePassExecuted, 0u);

    auto untoned = MakeWall(false, ExposureMode::Auto);
    untoned.environment.post.toneMapper = ToneMapper::None;
    (void)Render(untoned);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().autoExposurePassExecuted, 0u);
}

TEST_F(DiligentAutoExposureGPU, BrightensADarkSceneAndDarkensABrightOneToTheSameGrey)
{
    const auto darkManual = Centre(Render(MakeWall(false, ExposureMode::Manual)));
    const auto darkAuto = Centre(Render(MakeWall(false, ExposureMode::Auto)));
    const auto brightManual = Centre(Render(MakeWall(true, ExposureMode::Manual)));
    const auto brightAuto = Centre(Render(MakeWall(true, ExposureMode::Auto)));

    EXPECT_GT(darkAuto.r, darkManual.r + 40);
    EXPECT_LT(brightAuto.r, brightManual.r - 40);
    // Both are exposed as middle grey; the histogram's bins are about a
    // twelfth of an EV wide.
    EXPECT_NEAR(darkAuto.r, brightAuto.r, 6);
}

TEST_F(DiligentAutoExposureGPU, AtTheLimitsTheExposureIsExactAndOneEvDoublesIt)
{
    for (const float compensation : {0.0f, 1.0f})
    {
        SCOPED_TRACE(compensation);
        auto dark = MakeLimitedWall(false);
        dark.environment.post.exposureCompensation = compensation;
        const auto darkAuto = Render(dark);
        EXPECT_TRUE(SameFrame(
            darkAuto, Render(MakeManualWall(false, ExposureAt(2.0f, compensation))), kTolerance));

        auto bright = MakeLimitedWall(true);
        bright.environment.post.exposureCompensation = compensation;
        const auto brightAuto = Render(bright);
        EXPECT_TRUE(SameFrame(
            brightAuto, Render(MakeManualWall(true, ExposureAt(4.0f, compensation))), kTolerance));
    }
}

TEST_F(DiligentAutoExposureGPU, EasesTowardsBrightAtThreeEvAndTowardsDarkAtOneEvPerSecond)
{
    // Settled on the dark wall below the limits, the bright wall above them
    // moves the exposure 0.3 EV a frame until it reaches 4 EV; back on the
    // dark wall it moves 0.1 EV a frame. A manual frame would restart the
    // easing, so the auto frames are drawn first.
    constexpr int kUp = 8;
    constexpr int kDown = 5;
    (void)Render(MakeLimitedWall(false));
    std::vector<RenderFrameCapture> frames;
    for (int frame = 0; frame < kUp + kDown; ++frame)
    {
        auto view = MakeLimitedWall(frame < kUp);
        view.frameSeconds = kFrameSeconds;
        frames.push_back(Render(view));
    }

    float adapted = 2.0f;
    for (int frame = 0; frame < kUp + kDown; ++frame)
    {
        SCOPED_TRACE(frame);
        const bool bright = frame < kUp;
        adapted = bright ? std::min(adapted + 3.0f * kFrameSeconds, 4.0f)
                         : std::max(adapted - 1.0f * kFrameSeconds, 2.0f);
        EXPECT_TRUE(SameFrame(
            frames[frame], Render(MakeManualWall(bright, ExposureAt(adapted))), kTolerance));
    }
    EXPECT_FLOAT_EQ(adapted, 3.5f);
}

TEST_F(DiligentAutoExposureGPU, AfterManualFramesItStartsFromTheScene)
{
    (void)Render(MakeLimitedWall(false));
    (void)Render(MakeWall(false, ExposureMode::Manual));
    auto bright = MakeLimitedWall(true);
    bright.frameSeconds = kFrameSeconds;
    const auto first = Render(bright);
    EXPECT_TRUE(SameFrame(first, Render(MakeManualWall(true, ExposureAt(4.0f))), kTolerance));
}

TEST_F(DiligentAutoExposureGPU, ManualExposureIsTheSameAfterAutoFrames)
{
    const auto before = Render(MakeManualWall(true, 1.0f));
    (void)Render(MakeWall(true, ExposureMode::Auto));
    (void)Render(MakeWall(false, ExposureMode::Auto));
    const auto after = Render(MakeManualWall(true, 1.0f));
    EXPECT_TRUE(SameFrame(before, after, 0));
}
