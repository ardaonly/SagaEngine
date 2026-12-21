// SPDX-License-Identifier: MPL-2.0
/// @file DiligentRenderBackendTemporalAAGpuTests.cpp
/// @brief GPU tests for temporal anti-aliasing: which mode runs it, that a
///        still scene settles with soft edges, that moving objects and a
///        turning camera leave nothing behind, that it can be switched
///        off and on again, and that a camera cut starts it afresh.

#include "DiligentGpuTestFixture.h"

#include <array>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <vector>

using namespace SagaEngine::Render::Backend;
using namespace SagaEngine::Render::Scene;
namespace EngineRender = SagaEngine::Render;
namespace Math = SagaEngine::Math;
namespace Quality = SagaEngine::Render::Quality;
using Quality::AntiAliasingMode;
using Quality::RenderQualityPreset;

namespace
{

constexpr float kQuadHalfExtent = 0.4f;
constexpr float kTilt = 0.35f;

/// Where `world` lands on a capture of `width` by `height`, in pixels.
[[nodiscard]] std::array<float, 2> OnScreen(const Camera& camera,
                                            Math::Vec3 world,
                                            std::uint32_t width,
                                            std::uint32_t height)
{
    const auto& m = camera.viewProj;
    std::array<float, 4> clip{};
    for (int row = 0; row < 4; ++row)
        clip[row] = m.At(row, 0) * world.x + m.At(row, 1) * world.y + m.At(row, 2) * world.z +
                    m.At(row, 3);
    return {(clip[0] / clip[3] * 0.5f + 0.5f) * float(width),
            (0.5f - clip[1] / clip[3] * 0.5f) * float(height)};
}

/// How much of each pixel the tilted quad at `at` on the x axis truly
/// covers, from 8 by 8 samples a pixel.
[[nodiscard]] std::vector<float> TrueCoverage(const Camera& camera,
                                              float at,
                                              std::uint32_t width,
                                              std::uint32_t height)
{
    const float c = std::cos(kTilt);
    const float s = std::sin(kTilt);
    std::array<std::array<float, 2>, 4> corners{};
    const std::array<std::array<float, 2>, 4> local{
        {{-1.0f, -1.0f}, {1.0f, -1.0f}, {1.0f, 1.0f}, {-1.0f, 1.0f}}};
    for (std::size_t i = 0; i < corners.size(); ++i)
    {
        const float x = local[i][0] * kQuadHalfExtent;
        const float y = local[i][1] * kQuadHalfExtent;
        corners[i] = OnScreen(camera, {at + c * x - s * y, s * x + c * y, 0.0f}, width, height);
    }
    const auto inside = [&corners](float px, float py) {
        int sign = 0;
        for (std::size_t i = 0; i < corners.size(); ++i)
        {
            const auto& a = corners[i];
            const auto& b = corners[(i + 1u) % corners.size()];
            const float cross = (b[0] - a[0]) * (py - a[1]) - (b[1] - a[1]) * (px - a[0]);
            const int side = cross > 0.0f ? 1 : -1;
            if (sign != 0 && side != sign)
                return false;
            sign = side;
        }
        return true;
    };
    constexpr int kSamples = 8;
    std::vector<float> coverage(std::size_t(width) * height, 0.0f);
    for (std::uint32_t y = 0; y < height; ++y)
    {
        for (std::uint32_t x = 0; x < width; ++x)
        {
            int hits = 0;
            for (int sy = 0; sy < kSamples; ++sy)
            {
                for (int sx = 0; sx < kSamples; ++sx)
                    hits += inside(x + (sx + 0.5f) / kSamples, y + (sy + 0.5f) / kSamples) ? 1 : 0;
            }
            coverage[std::size_t(y) * width + x] = float(hits) / float(kSamples * kSamples);
        }
    }
    return coverage;
}

/// How far, summed over the pixels the quad's edges cross, the frame's
/// brightness is from the quad's own brightness times its true coverage.
[[nodiscard]] float EdgeError(const RenderFrameCapture& capture,
                              const std::vector<float>& coverage,
                              float quadLuma)
{
    float error = 0.0f;
    for (std::uint32_t y = 0; y < capture.height; ++y)
    {
        for (std::uint32_t x = 0; x < capture.width; ++x)
        {
            const float covered = coverage[std::size_t(y) * capture.width + x];
            if (covered <= 0.0f || covered >= 1.0f)
                continue;
            error += std::abs(
                SagaTests::Render::Luminance(SagaTests::Render::PixelAt(capture, x, y)) -
                quadLuma * covered);
        }
    }
    return error;
}

[[nodiscard]] float LumaAt(const RenderFrameCapture& capture, std::uint32_t x, std::uint32_t y)
{
    return SagaTests::Render::Luminance(SagaTests::Render::PixelAt(capture, x, y));
}

/// Pixels whose brightness differs by more than `tolerance` between the two
/// frames, leaving out those of `reference` that lie on an edge.
[[nodiscard]] std::uint32_t CountDifferingAwayFromEdges(const RenderFrameCapture& frame,
                                                        const RenderFrameCapture& reference,
                                                        float tolerance)
{
    std::uint32_t differing = 0;
    for (std::uint32_t y = 2; y + 2 < reference.height; ++y)
    {
        for (std::uint32_t x = 2; x + 2 < reference.width; ++x)
        {
            const float luma = LumaAt(reference, x, y);
            bool edge = false;
            for (int dy = -2; dy <= 2 && !edge; ++dy)
            {
                for (int dx = -2; dx <= 2 && !edge; ++dx)
                    edge = std::abs(LumaAt(reference, x + dx, y + dy) - luma) > 20.0f;
            }
            if (!edge && std::abs(LumaAt(frame, x, y) - luma) > tolerance)
                ++differing;
        }
    }
    return differing;
}

[[nodiscard]] bool SameFrame(const RenderFrameCapture& a, const RenderFrameCapture& b)
{
    return a.width == b.width && a.height == b.height && a.pixels == b.pixels;
}

[[nodiscard]] Quality::RenderQualitySettings HighWith(AntiAliasingMode mode)
{
    auto settings = Quality::MakeRenderQualitySettings(RenderQualityPreset::High);
    settings.antiAliasing.mode = mode;
    return settings;
}

} // namespace

class DiligentTemporalAAGPU : public DiligentGPU
{
protected:
    void SetUp() override
    {
        DiligentGPU::SetUp();
        m_Mesh = m_Backend.CreateMesh(SagaTests::Render::BuildQuadMeshAsset(kQuadHalfExtent, 0.0f));
        m_Material = CreateSolidMaterial(611u, {230u, 230u, 230u, 255u}, &m_Texture);
    }

    void TearDown() override
    {
        m_Backend.DestroyMaterial(m_Material);
        m_Backend.DestroyTexture(m_Texture);
        m_Backend.DestroyMesh(m_Mesh);
        DiligentGPU::TearDown();
    }

    /// A bright quad 0.8 wide at `x`, turned about the view axis so every side is a
    /// stair, drawn as `entity`.
    [[nodiscard]] RenderView TiltedQuadAt(
        float x,
        EngineRender::World::RenderEntityId entity = EngineRender::World::RenderEntityId::kInvalid,
        ToneMapper toneMapper = ToneMapper::Aces)
    {
        const auto tilt = Math::Quat::FromAxisAngle({0.0f, 0.0f, 1.0f}, kTilt);
        auto view = MakeSingleDrawView(m_Mesh,
                                       m_Material,
                                       Math::Mat4::FromTranslation({x, 0.0f, 0.0f}) *
                                           Math::Mat4::FromQuat(tilt));
        view.drawItems.front().entity = entity;
        view.environment.post.toneMapper = toneMapper;
        return view;
    }

    /// Draws `frames` frames with `settings`, frame i seen by camera(i) as
    /// view(i), and returns the last one.
    RenderFrameCapture RenderFrames(const Quality::RenderQualitySettings& settings,
                                    int frames,
                                    const std::function<RenderView(int)>& view,
                                    const std::function<Camera(int)>& camera)
    {
        m_Backend.SetQualitySettings(settings);
        for (int frame = 0; frame + 1 < frames; ++frame)
        {
            m_Backend.BeginFrame();
            m_Backend.Submit(camera(frame), view(frame));
            m_Backend.EndFrame();
        }
        return RenderAndCapture(camera(frames - 1), view(frames - 1));
    }

    RenderFrameCapture RenderStill(const Quality::RenderQualitySettings& settings, int frames)
    {
        return RenderFrames(
            settings,
            frames,
            [this](int) { return TiltedQuadAt(0.0f); },
            [](int) { return SagaTests::Render::MakeCamera(); });
    }

    /// Slides the quad `quadAt` draws along x over twenty frames and checks
    /// that it leaves nothing behind, stays whole and keeps soft edges.
    void ExpectMovesCleanly(const std::function<RenderView(float)>& quadAt)
    {
        constexpr float kStart = -0.8f;
        constexpr float kStep = 0.06f;
        constexpr int kFrames = 20;
        const auto camera = SagaTests::Render::MakeCamera();
        const auto moving = RenderFrames(
            HighWith(AntiAliasingMode::Taa),
            kFrames,
            [&quadAt](int frame) { return quadAt(kStart + kStep * frame); },
            [&camera](int) { return camera; });
        const float at = kStart + kStep * (kFrames - 1);

        // Where the quad was a few frames ago is background again, and the quad
        // is whole where it is now.
        for (float x = at - 1.4f; x < at - 0.8f; x += 0.05f)
        {
            for (float y = -0.3f; y <= 0.3f; y += 0.1f)
            {
                EXPECT_LT(SagaTests::Render::Luminance(
                              SagaTests::Render::PixelSeenAt(moving, camera, {x, y, 0.0f})),
                          10.0f)
                    << x << ", " << y;
            }
        }
        for (float x = at - 0.3f; x <= at + 0.3f; x += 0.1f)
        {
            EXPECT_GT(SagaTests::Render::Luminance(
                          SagaTests::Render::PixelSeenAt(moving, camera, {x, 0.0f, 0.0f})),
                      150.0f)
                << x;
        }

        // Away from its edges it matches the quad drawn there without
        // anti-aliasing, and its edges stay smoother: the history follows the
        // quad.
        const auto still = RenderFrames(
            HighWith(AntiAliasingMode::Off),
            1,
            [&quadAt, at](int) { return quadAt(at); },
            [&camera](int) { return camera; });
        EXPECT_LT(CountDifferingAwayFromEdges(moving, still, 24.0f), 20u);
        const auto coverage = TrueCoverage(camera, at, kWidth, kHeight);
        const float quad = SagaTests::Render::Luminance(
            SagaTests::Render::PixelSeenAt(still, camera, {at, 0.0f, 0.0f}));
        EXPECT_LT(EdgeError(moving, coverage, quad), EdgeError(still, coverage, quad) * 0.7f);
    }

    EngineRender::World::MeshId m_Mesh = EngineRender::World::MeshId::kInvalid;
    EngineRender::World::MaterialId m_Material = EngineRender::World::MaterialId::kInvalid;
    EngineRender::TextureHandle m_Texture = EngineRender::TextureHandle::kInvalid;
};

TEST_F(DiligentTemporalAAGPU, OnlyTheTemporalModeRunsIt)
{
    (void)RenderStill(HighWith(AntiAliasingMode::Taa), 1);
    auto diag = m_Backend.LastFrameDiagnostics();
    EXPECT_EQ(diag.motionVectorsWritten, 1u);
    EXPECT_EQ(diag.temporalAAPassExecuted, 1u);
    EXPECT_EQ(diag.smaaPassExecuted, 0u);

    for (const auto mode : {AntiAliasingMode::Smaa, AntiAliasingMode::Off})
    {
        SCOPED_TRACE(static_cast<int>(mode));
        (void)RenderStill(HighWith(mode), 1);
        diag = m_Backend.LastFrameDiagnostics();
        EXPECT_EQ(diag.motionVectorsWritten, 0u);
        EXPECT_EQ(diag.temporalAAPassExecuted, 0u);
    }
}

TEST_F(DiligentTemporalAAGPU, AStillSceneSettlesCloserToTheTrueEdgesThanSmaa)
{
    const auto hard = RenderStill(HighWith(AntiAliasingMode::Off), 1);
    const auto smaa = RenderStill(HighWith(AntiAliasingMode::Smaa), 1);
    const auto settled = RenderStill(HighWith(AntiAliasingMode::Taa), 24);
    const auto next = RenderStill(HighWith(AntiAliasingMode::Taa), 1);

    // Each edge pixel should show the quad as much as the quad covers it.
    const auto coverage = TrueCoverage(SagaTests::Render::MakeCamera(), 0.0f, kWidth, kHeight);
    const float quad = LumaAt(hard, kWidth / 2u, kHeight / 2u);
    const float hardError = EdgeError(hard, coverage, quad);
    const float smaaError = EdgeError(smaa, coverage, quad);
    const float taaError = EdgeError(settled, coverage, quad);
    EXPECT_LT(smaaError, hardError);
    EXPECT_LT(taaError, smaaError * 0.7f)
        << "hard " << hardError << ", SMAA " << smaaError << ", TAA " << taaError;
    // Settled: the next frame, with the camera shifted again, hardly moves
    // an edge.
    EXPECT_LT(CountDifferingAwayFromEdges(next, settled, 12.0f) +
                  CountDifferingAwayFromEdges(settled, next, 12.0f),
              20u);
    // The middle of the quad and the background keep their colour.
    EXPECT_NEAR(LumaAt(settled, kWidth / 2u, kHeight / 2u),
                LumaAt(hard, kWidth / 2u, kHeight / 2u),
                2.0f);
    EXPECT_NEAR(LumaAt(settled, 2u, 2u), LumaAt(hard, 2u, 2u), 2.0f);
}

TEST_F(DiligentTemporalAAGPU, AMovingQuadLeavesNoTrail)
{
    constexpr auto kEntity = static_cast<EngineRender::World::RenderEntityId>(7u);
    ExpectMovesCleanly([this](float at) { return TiltedQuadAt(at, kEntity); });
}

TEST_F(DiligentTemporalAAGPU, AQuadMovedByItsBoneLeavesNoTrail)
{
    // Every vertex follows bone 0 in full, and the bone carries the quad
    // along: its motion comes from last frame's palette, not its model.
    auto asset = SagaTests::Render::BuildQuadMeshAsset(kQuadHalfExtent,
                                                       0.0f,
                                                       "TemporalAASkinnedQuad");
    for (auto& vertex : asset.lods[0].vertices)
        vertex.boneWeights[0] = 1.0f;
    const auto skinned = m_Backend.CreateMesh(asset);
    ASSERT_NE(skinned, EngineRender::World::MeshId::kInvalid);
    std::array<float, 16> bone{};
    ExpectMovesCleanly([&](float at) {
        auto view = TiltedQuadAt(0.0f, static_cast<EngineRender::World::RenderEntityId>(11u));
        auto& item = view.drawItems.front();
        const auto placed = item.model;
        const auto moved = Math::Mat4::FromTranslation({at, 0.0f, 0.0f}) * placed;
        std::copy(moved.Data(), moved.Data() + 16, bone.begin());
        item.mesh = skinned;
        item.model = Math::Mat4::Identity();
        item.boneMatrices = bone.data();
        item.boneCount = 1u;
        return view;
    });
    m_Backend.DestroyMesh(skinned);
}

TEST_F(DiligentTemporalAAGPU, WhatAMovingQuadUncoversIsNotTintedByIt)
{
    // A dark grey quad slides over a fine black and white checker. Around a
    // pixel it uncovers, this frame's colours span black to white, so grey
    // passes the colour clip: only the depth shows that the history there
    // held the quad, not the checker.
    constexpr std::uint32_t kCells = 128u;
    std::vector<std::uint8_t> checker(kCells * kCells * 4u, 255u);
    for (std::uint32_t y = 0; y < kCells; ++y)
    {
        for (std::uint32_t x = 0; x < kCells; ++x)
        {
            const std::uint8_t value = (x + y) % 2u == 0u ? 255u : 0u;
            for (std::uint32_t c = 0; c < 3u; ++c)
                checker[(y * kCells + x) * 4u + c] = value;
        }
    }
    const auto checkerTexture = m_Backend.CreateTexture(kCells, kCells, checker.data());
    const auto checkerMaterial = m_Backend.CreateMaterial(
        SagaTests::Render::MakeMaterial(612u, checkerTexture));
    const auto backMesh = m_Backend.CreateMesh(SagaTests::Render::BuildQuadMeshAsset(1.6f, -0.5f));
    EngineRender::TextureHandle greyTexture = EngineRender::TextureHandle::kInvalid;
    const auto grey = CreateSolidMaterial(613u, {40u, 40u, 40u, 255u}, &greyTexture);

    constexpr float kStart = -1.0f;
    constexpr float kStep = 0.15f;
    constexpr int kFrames = 9;
    const auto scene = [&](int frame) {
        RenderView view = MakeSingleDrawView(backMesh, checkerMaterial, Math::Mat4::Identity());
        view.drawItems.front().entity = static_cast<EngineRender::World::RenderEntityId>(8u);
        view.environment.post.toneMapper = ToneMapper::Aces;
        DrawItem front{};
        front.mesh = m_Mesh;
        front.material = grey;
        front.entity = static_cast<EngineRender::World::RenderEntityId>(9u);
        front.model = Math::Mat4::FromTranslation({kStart + kStep * frame, 0.0f, 0.0f}) *
                      Math::Mat4::FromQuat(Math::Quat::FromAxisAngle({0.0f, 0.0f, 1.0f}, kTilt));
        view.drawItems.push_back(front);
        return view;
    };
    const auto camera = SagaTests::Render::MakeCamera();
    const auto still = [&camera](int) { return camera; };
    const auto moved = RenderFrames(HighWith(AntiAliasingMode::Taa), kFrames, scene, still);
    const auto reference = RenderFrames(
        HighWith(AntiAliasingMode::Off), 1, [&](int) { return scene(kFrames - 1); }, still);

    // Behind the quad, where it was over the last three frames, the checker
    // is as bright on average as when drawn there without anti-aliasing; a
    // trail of the quad would darken it.
    const float at = kStart + kStep * (kFrames - 1);
    const auto low = OnScreen(camera, {at - 1.0f, -0.25f, -0.5f}, kWidth, kHeight);
    const auto high = OnScreen(camera, {at - 0.6f, 0.25f, -0.5f}, kWidth, kHeight);
    float brightness = 0.0f;
    float expected = 0.0f;
    std::uint32_t pixels = 0;
    for (auto y = static_cast<std::uint32_t>(high[1]); y < static_cast<std::uint32_t>(low[1]); ++y)
    {
        for (auto x = static_cast<std::uint32_t>(low[0]); x < static_cast<std::uint32_t>(high[0]);
             ++x)
        {
            brightness += LumaAt(moved, x, y);
            expected += LumaAt(reference, x, y);
            ++pixels;
        }
    }
    ASSERT_GT(pixels, 100u);
    EXPECT_NEAR(brightness / pixels, expected / pixels, 6.0f);

    m_Backend.DestroyMaterial(grey);
    m_Backend.DestroyTexture(greyTexture);
    m_Backend.DestroyMesh(backMesh);
    m_Backend.DestroyMaterial(checkerMaterial);
    m_Backend.DestroyTexture(checkerTexture);
}

TEST_F(DiligentTemporalAAGPU, TurningTheCameraRevealsTheSceneCleanly)
{
    // The camera swings round the quad and tips up, so the quad sweeps
    // across the screen and uncovers sky it hid, and the sky, which no draw
    // gives motion, moves with the camera alone.
    const auto turned = [](int frame) {
        auto camera = SagaTests::Render::MakeCamera();
        const float angle = -0.5f + 0.05f * static_cast<float>(frame);
        camera.position = {3.0f * std::sin(angle), 0.0f, 3.0f * std::cos(angle)};
        camera.view = Math::Mat4::LookAtRH(camera.position,
                                           {0.4f, 0.1f * static_cast<float>(frame), 0.0f},
                                           {0.0f, 1.0f, 0.0f});
        camera.RecomputeViewProj();
        camera.RecomputeFrustum();
        return camera;
    };
    constexpr int kFrames = 12;
    const auto quad = [this](int) {
        auto view = TiltedQuadAt(0.0f);
        view.environment.sky.enabled = true;
        view.lighting.directionalEnabled = true;
        view.lighting.directional.direction = {0.25f, -0.35f, 1.0f};
        return view;
    };
    const auto swept = RenderFrames(HighWith(AntiAliasingMode::Taa), kFrames, quad, turned);
    const auto reference = RenderFrames(HighWith(AntiAliasingMode::Off), 1, quad, [&turned](int) {
        return turned(kFrames - 1);
    });
    EXPECT_LT(CountDifferingAwayFromEdges(swept, reference, 24.0f), 20u);

    // The sun's disc, followed into the history by the camera's motion
    // alone, keeps its size.
    const auto sunPixels = [](const RenderFrameCapture& capture) {
        return SagaTests::Render::CountPixelsMatching(capture, [](SagaTests::Render::Rgba8 c) {
            return SagaTests::Render::Luminance(c) > 235.0f;
        });
    };
    const auto sun = sunPixels(reference);
    ASSERT_GT(sun, 50u);
    EXPECT_NEAR(static_cast<float>(sunPixels(swept)), static_cast<float>(sun), sun * 0.08f);
}

TEST_F(DiligentTemporalAAGPU, SwitchingOffAndBackOnDrawsTheSameFrame)
{
    const auto first = RenderStill(HighWith(AntiAliasingMode::Taa), 6);
    (void)RenderStill(HighWith(AntiAliasingMode::Smaa), 1);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().temporalAAPassExecuted, 0u);

    // Off forgets the history and the jitter; on again starts both afresh.
    const auto again = RenderStill(HighWith(AntiAliasingMode::Taa), 6);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().temporalAAPassExecuted, 1u);
    EXPECT_TRUE(SameFrame(first, again));
}

TEST_F(DiligentTemporalAAGPU, ACutStartsAfreshFromTheNewShot)
{
    const auto camera = [](int) { return SagaTests::Render::MakeCamera(); };
    const auto firstShot = [this](int) { return TiltedQuadAt(-0.6f); };
    const auto secondShot = [this](int) { return TiltedQuadAt(0.6f); };

    // The second shot's first frame, with nothing kept from before.
    (void)RenderStill(HighWith(AntiAliasingMode::Smaa), 1);
    const auto fresh = RenderFrames(HighWith(AntiAliasingMode::Taa), 1, secondShot, camera);

    // After eight frames of the first shot, the cut draws exactly that
    // frame: the history and the jitter start again.
    (void)RenderFrames(HighWith(AntiAliasingMode::Taa), 8, firstShot, camera);
    auto cut = secondShot(0);
    cut.cameraCut = true;
    EXPECT_TRUE(SameFrame(RenderAndCapture(camera(0), cut), fresh));
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().temporalAAPassExecuted, 1u);

    // Without it the first shot's frames carry on into the second.
    (void)RenderFrames(HighWith(AntiAliasingMode::Taa), 8, firstShot, camera);
    EXPECT_FALSE(SameFrame(RenderAndCapture(camera(0), secondShot(0)), fresh));
}

TEST_F(DiligentTemporalAAGPU, WithoutToneMappingNothingRuns)
{
    // The history lives in the offscreen scene, which only the tone-mapped
    // path has.
    (void)RenderFrames(
        HighWith(AntiAliasingMode::Taa),
        2,
        [this](int) {
            return TiltedQuadAt(0.0f,
                                EngineRender::World::RenderEntityId::kInvalid,
                                ToneMapper::None);
        },
        [](int) { return SagaTests::Render::MakeCamera(); });
    const auto diag = m_Backend.LastFrameDiagnostics();
    EXPECT_EQ(diag.motionVectorsWritten, 0u);
    EXPECT_EQ(diag.temporalAAPassExecuted, 0u);
}
