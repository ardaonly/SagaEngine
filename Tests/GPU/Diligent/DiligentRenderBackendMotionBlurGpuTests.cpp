// SPDX-License-Identifier: MPL-2.0
/// @file DiligentRenderBackendMotionBlurGpuTests.cpp
/// @brief GPU tests for motion blur: a box moving sideways blurs along its
///        path and not across it, with or without temporal anti-aliasing;
///        a longer shutter blurs more; a turning camera blurs the whole
///        frame; a box standing still in front of a moving one keeps its
///        edge; a still frame, or one without the shutter, the quality or
///        a tone mapper, stays as it was; and a camera cut smears nothing.

#include "DiligentGpuTestFixture.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

using namespace SagaEngine::Render::Backend;
using namespace SagaEngine::Render::Scene;
namespace EngineRender = SagaEngine::Render;
namespace Math = SagaEngine::Math;
namespace Quality = SagaEngine::Render::Quality;

namespace
{

constexpr auto kMovingBox = static_cast<EngineRender::World::RenderEntityId>(41u);
constexpr auto kStillBox = static_cast<EngineRender::World::RenderEntityId>(42u);
constexpr auto kWall = static_cast<EngineRender::World::RenderEntityId>(43u);

[[nodiscard]] Camera LookingAlong(float yaw)
{
    Camera camera{};
    camera.position = {0.0f, 0.0f, 0.0f};
    camera.view = Math::Mat4::LookAtRH(camera.position,
                                       {std::sin(yaw), 0.0f, -std::cos(yaw)},
                                       {0.0f, 1.0f, 0.0f});
    camera.projection = Math::Mat4::PerspectiveRH_ZO(0.8f, 4.0f / 3.0f, 0.1f, 100.0f);
    camera.RecomputeViewProj();
    camera.RecomputeFrustum();
    return camera;
}

[[nodiscard]] float Light(const RenderFrameCapture& capture, int x, int y)
{
    return SagaTests::Render::Luminance(SagaTests::Render::PixelAt(
        capture, static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y)));
}

/// How many pixels from `from` stepping by (`dx`, `dy`) lie part of the way
/// between `dark` and `bright`: one or two for a sharp edge, many for a
/// blurred one.
[[nodiscard]] int Smeared(const RenderFrameCapture& capture,
                          int x,
                          int y,
                          int dx,
                          int dy,
                          int steps,
                          float dark,
                          float bright)
{
    int count = 0;
    for (int i = 0; i < steps; ++i, x += dx, y += dy)
    {
        const float t = (Light(capture, x, y) - dark) / (bright - dark);
        count += t > 0.1f && t < 0.9f ? 1 : 0;
    }
    return count;
}

/// How far apart the darkest and the brightest light along a row are,
/// each averaged over seven pixels so the blur's grain does not count.
[[nodiscard]] float Contrast(const RenderFrameCapture& capture, int row, int from, int to)
{
    float darkest = 1.0e9f;
    float brightest = -1.0e9f;
    for (int x = from + 3; x < to - 3; ++x)
    {
        float light = 0.0f;
        for (int i = -3; i <= 3; ++i)
            light += Light(capture, x + i, row) / 7.0f;
        darkest = std::min(darkest, light);
        brightest = std::max(brightest, light);
    }
    return brightest - darkest;
}

[[nodiscard]] bool SameFrame(const RenderFrameCapture& a, const RenderFrameCapture& b)
{
    return a.width == b.width && a.height == b.height && a.pixels == b.pixels;
}

} // namespace

class DiligentMotionBlurGPU : public DiligentGPU
{
protected:
    void SetUp() override
    {
        DiligentGPU::SetUp();
        m_Cube = m_Backend.CreateMesh(SagaTests::Render::BuildIndexedCubeMeshAsset());
        m_White = CreateSolidMaterial(841u,
                                      {255u, 255u, 255u, 255u},
                                      &m_WhiteTexture,
                                      EngineRender::OpaqueShadingModel::Unlit);
        m_Dark = CreateSolidMaterial(
            842u, {20u, 20u, 20u, 255u}, &m_DarkTexture, EngineRender::OpaqueShadingModel::Unlit);
        UseQuality(true, Quality::AntiAliasingMode::Off);
    }

    void TearDown() override
    {
        m_Backend.DestroyMaterial(m_White);
        m_Backend.DestroyMaterial(m_Dark);
        m_Backend.DestroyTexture(m_WhiteTexture);
        m_Backend.DestroyTexture(m_DarkTexture);
        m_Backend.DestroyMesh(m_Cube);
        DiligentGPU::TearDown();
    }

    void UseQuality(bool enabled, Quality::AntiAliasingMode antiAliasing)
    {
        auto settings = Quality::MakeRenderQualitySettings(Quality::RenderQualityPreset::High);
        settings.antiAliasing.mode = antiAliasing;
        settings.bloom.enabled = false;
        settings.motionBlur.enabled = enabled;
        settings.motionBlur.samples = 16u;
        settings.motionBlur.maxBlur = 0.05f;
        m_Backend.SetQualitySettings(settings);
    }

    void AddBox(RenderView& view,
                EngineRender::World::MaterialId material,
                EngineRender::World::RenderEntityId entity,
                Math::Vec3 centre,
                Math::Vec3 size) const
    {
        DrawItem box{};
        box.mesh = m_Cube;
        box.material = material;
        box.entity = entity;
        box.model = Math::Mat4::FromTranslation(centre) * Math::Mat4::FromScale(size);
        view.drawItems.push_back(box);
    }

    /// A dark wall far behind and a white box `x` metres right of the
    /// middle, 5 m away.
    [[nodiscard]] RenderView BoxAt(float x, float shutter) const
    {
        RenderView view{};
        AddBox(view, m_Dark, kWall, {0.0f, 0.0f, -20.0f}, {40.0f, 30.0f, 0.1f});
        AddBox(view, m_White, kMovingBox, {x, 0.0f, -5.0f}, {1.0f, 1.0f, 0.1f});
        view.environment.post.toneMapper = ToneMapper::Aces;
        view.environment.post.motionBlur.enabled = shutter > 0.0f;
        view.environment.post.motionBlur.shutter = shutter;
        return view;
    }

    /// Draws the box `distance` metres left of the middle and then in the
    /// middle, and returns the second frame.
    [[nodiscard]] RenderFrameCapture Moved(float distance, float shutter)
    {
        const auto camera = LookingAlong(0.0f);
        (void)RenderAndCapture(camera, BoxAt(-distance, shutter));
        return RenderAndCapture(camera, BoxAt(0.0f, shutter));
    }

    /// The box's right edge, its top edge, and the light of the box and of
    /// the wall.
    struct Edges
    {
        int right = 0;
        int top = 0;
        int row = 0;
        int column = 0;
        float dark = 0.0f;
        float bright = 0.0f;
    };

    [[nodiscard]] Edges EdgesOf(const RenderFrameCapture& sharp) const
    {
        Edges edges{};
        edges.row = static_cast<int>(sharp.height / 2u);
        edges.dark = Light(sharp, 4, 4);
        edges.bright = Light(sharp, static_cast<int>(sharp.width / 2u), edges.row);
        const float half = 0.5f * (edges.dark + edges.bright);
        edges.right = static_cast<int>(sharp.width / 2u);
        while (Light(sharp, edges.right + 1, edges.row) > half)
            ++edges.right;
        edges.column = static_cast<int>(sharp.width / 2u);
        edges.top = edges.row;
        while (Light(sharp, edges.column, edges.top - 1) > half)
            --edges.top;
        return edges;
    }

    EngineRender::World::MeshId m_Cube = EngineRender::World::MeshId::kInvalid;
    EngineRender::World::MaterialId m_White = EngineRender::World::MaterialId::kInvalid;
    EngineRender::World::MaterialId m_Dark = EngineRender::World::MaterialId::kInvalid;
    EngineRender::TextureHandle m_WhiteTexture = EngineRender::TextureHandle::kInvalid;
    EngineRender::TextureHandle m_DarkTexture = EngineRender::TextureHandle::kInvalid;
};

TEST_F(DiligentMotionBlurGPU, AMovingBoxBlursAlongItsPathAndNotAcrossIt)
{
    const auto camera = LookingAlong(0.0f);
    const auto sharp = RenderAndCapture(camera, BoxAt(0.0f, 0.0f));
    const auto edges = EdgesOf(sharp);
    ASSERT_GT(edges.bright, edges.dark + 100.0f);
    EXPECT_LE(Smeared(sharp, edges.right - 12, edges.row, 1, 0, 24, edges.dark, edges.bright), 2);

    // A metre at 5 m is about 57 pixels; half of that over half the frame
    // blurs 14 pixels to either side.
    const auto blurred = Moved(1.0f, 0.5f);
    const auto diag = m_Backend.LastFrameDiagnostics();
    EXPECT_EQ(diag.motionBlurPassExecuted, 1u);
    EXPECT_EQ(diag.motionVectorsWritten, 1u);
    EXPECT_EQ(diag.temporalAAPassExecuted, 0u);
    EXPECT_EQ(diag.motionBlurTileSize, 16u);
    EXPECT_GE(Smeared(blurred, edges.right - 12, edges.row, 1, 0, 24, edges.dark, edges.bright), 8);
    // Across the motion, the top edge stays sharp.
    EXPECT_LE(Smeared(blurred, edges.column, edges.top - 8, 0, 1, 16, edges.dark, edges.bright), 2);
}

TEST_F(DiligentMotionBlurGPU, ALongerShutterBlursMore)
{
    const auto camera = LookingAlong(0.0f);
    const auto edges = EdgesOf(RenderAndCapture(camera, BoxAt(0.0f, 0.0f)));
    const auto brief = Moved(0.3f, 0.2f);
    const auto open = Moved(0.3f, 1.0f);
    const int briefSmear = Smeared(
        brief, edges.right - 14, edges.row, 1, 0, 28, edges.dark, edges.bright);
    const int openSmear = Smeared(
        open, edges.right - 14, edges.row, 1, 0, 28, edges.dark, edges.bright);
    EXPECT_GE(openSmear, briefSmear + 6) << openSmear << " vs " << briefSmear;
}

TEST_F(DiligentMotionBlurGPU, UnderTemporalAntiAliasingTheMovingBoxBlursToo)
{
    UseQuality(true, Quality::AntiAliasingMode::Taa);
    const auto camera = LookingAlong(0.0f);
    const auto edges = EdgesOf(RenderAndCapture(camera, BoxAt(0.0f, 0.0f)));
    const auto blurred = Moved(1.0f, 0.5f);
    const auto diag = m_Backend.LastFrameDiagnostics();
    EXPECT_EQ(diag.motionBlurPassExecuted, 1u);
    EXPECT_EQ(diag.temporalAAPassExecuted, 1u);
    EXPECT_GE(Smeared(blurred, edges.right - 12, edges.row, 1, 0, 24, edges.dark, edges.bright), 8);
}

TEST_F(DiligentMotionBlurGPU, ATurningCameraBlursTheWholeFrame)
{
    // White stripes on the wall, which stands still while the camera turns.
    RenderView view{};
    AddBox(view, m_Dark, kWall, {0.0f, 0.0f, -10.05f}, {30.0f, 10.0f, 0.1f});
    for (float x = -14.0f; x < 14.0f; x += 0.8f)
        AddBox(view,
               m_White,
               EngineRender::World::RenderEntityId::kInvalid,
               {x, 0.0f, -10.0f},
               {0.4f, 10.0f, 0.02f});
    view.environment.post.toneMapper = ToneMapper::Aces;
    const auto sharp = RenderAndCapture(LookingAlong(0.1f), view);
    const int row = static_cast<int>(sharp.height / 2u);
    const int last = static_cast<int>(sharp.width) - 4;
    const float sharpContrast = Contrast(sharp, row, 4, last);
    ASSERT_GT(sharpContrast, 100.0f);

    view.environment.post.motionBlur.enabled = true;
    (void)RenderAndCapture(LookingAlong(0.0f), view);
    const auto turning = RenderAndCapture(LookingAlong(0.1f), view);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().motionBlurPassExecuted, 1u);
    EXPECT_LT(Contrast(turning, row, 4, last), 0.6f * sharpContrast);
}

TEST_F(DiligentMotionBlurGPU, AStillBoxInFrontOfAMovingOneKeepsItsEdge)
{
    // A still box in front on the left; a box behind it moves fast to the
    // left, out from behind it.
    const auto camera = LookingAlong(0.0f);
    const auto scene = [&](float x, bool blur) {
        RenderView view{};
        AddBox(view, m_Dark, kWall, {0.0f, 0.0f, -20.0f}, {40.0f, 30.0f, 0.1f});
        AddBox(view, m_White, kMovingBox, {x, 0.0f, -8.0f}, {2.0f, 2.0f, 0.1f});
        AddBox(view, m_Dark, kStillBox, {-0.25f, 0.0f, -3.0f}, {0.5f, 0.5f, 0.1f});
        view.environment.post.toneMapper = ToneMapper::Aces;
        view.environment.post.motionBlur.enabled = blur;
        return view;
    };
    const auto plain = RenderAndCapture(camera, scene(0.0f, false));
    (void)RenderAndCapture(camera, scene(1.5f, true));
    const auto blurred = RenderAndCapture(camera, scene(0.0f, true));
    ASSERT_EQ(m_Backend.LastFrameDiagnostics().motionBlurPassExecuted, 1u);

    // Just inside the still box's right edge, at the middle of the frame,
    // it keeps its dark; past it the moving box is smeared.
    const int row = static_cast<int>(plain.height / 2u);
    const int middle = static_cast<int>(plain.width / 2u);
    for (int x = middle - 6; x < middle - 1; ++x)
        EXPECT_NEAR(Light(blurred, x, row), Light(plain, x, row), 3.0f) << "at " << x;
    float plainRight = 0.0f;
    float blurredRight = 0.0f;
    for (int x = middle + 1; x < middle + 40; ++x)
    {
        plainRight += Light(plain, x, row);
        blurredRight += Light(blurred, x, row);
    }
    EXPECT_GT(std::abs(blurredRight - plainRight), 100.0f);
}

TEST_F(DiligentMotionBlurGPU, AStillFrameOrOneWithoutTheShutterQualityOrToneMapperIsTheSame)
{
    const auto camera = LookingAlong(0.0f);
    // Nothing moved: the frame is the same byte for byte.
    const auto plain = RenderAndCapture(camera, BoxAt(0.0f, 0.0f));
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().motionVectorsWritten, 0u);
    (void)RenderAndCapture(camera, BoxAt(0.0f, 0.5f));
    EXPECT_TRUE(SameFrame(RenderAndCapture(camera, BoxAt(0.0f, 0.5f)), plain));
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().motionBlurPassExecuted, 1u);

    // The box moves, but the shutter is shut.
    const auto shut = [&](float x) {
        auto view = BoxAt(x, 0.5f);
        view.environment.post.motionBlur.shutter = 0.0f;
        return view;
    };
    (void)RenderAndCapture(camera, BoxAt(-0.5f, 0.0f));
    const auto expected = RenderAndCapture(camera, BoxAt(0.0f, 0.0f));
    (void)RenderAndCapture(camera, shut(-0.5f));
    EXPECT_TRUE(SameFrame(RenderAndCapture(camera, shut(0.0f)), expected));
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().motionBlurPassExecuted, 0u);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().motionVectorsWritten, 0u);

    // The quality off.
    UseQuality(false, Quality::AntiAliasingMode::Off);
    EXPECT_TRUE(SameFrame(Moved(0.5f, 0.5f), expected));
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().motionBlurPassExecuted, 0u);

    // No tone mapper: the scene is drawn straight into the back buffer.
    UseQuality(true, Quality::AntiAliasingMode::Off);
    const auto direct = [&](float x, float shutter) {
        auto view = BoxAt(x, shutter);
        view.environment.post.toneMapper = ToneMapper::None;
        return view;
    };
    (void)RenderAndCapture(camera, direct(-0.5f, 0.0f));
    const auto directPlain = RenderAndCapture(camera, direct(0.0f, 0.0f));
    (void)RenderAndCapture(camera, direct(-0.5f, 0.5f));
    EXPECT_TRUE(SameFrame(RenderAndCapture(camera, direct(0.0f, 0.5f)), directPlain));
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().motionBlurPassExecuted, 0u);
}

TEST_F(DiligentMotionBlurGPU, ACutSmearsNeitherTheBoxNorTheJumpingCamera)
{
    // After a cut the box that moved and the camera that turned are where
    // the new shot starts: nothing moved, so nothing is smeared.
    const auto ahead = LookingAlong(0.0f);
    const auto plain = RenderAndCapture(ahead, BoxAt(0.0f, 0.0f));
    (void)RenderAndCapture(ahead, BoxAt(-0.5f, 0.5f));
    auto cut = BoxAt(0.0f, 0.5f);
    cut.cameraCut = true;
    EXPECT_TRUE(SameFrame(RenderAndCapture(ahead, cut), plain));
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().motionBlurPassExecuted, 1u);
    (void)RenderAndCapture(ahead, BoxAt(-0.5f, 0.5f));
    EXPECT_FALSE(SameFrame(RenderAndCapture(ahead, BoxAt(0.0f, 0.5f)), plain));

    const auto turned = LookingAlong(0.1f);
    const auto turnedPlain = RenderAndCapture(turned, BoxAt(0.0f, 0.0f));
    (void)RenderAndCapture(ahead, BoxAt(0.0f, 0.5f));
    EXPECT_TRUE(SameFrame(RenderAndCapture(turned, cut), turnedPlain));
    (void)RenderAndCapture(ahead, BoxAt(0.0f, 0.5f));
    EXPECT_FALSE(SameFrame(RenderAndCapture(turned, BoxAt(0.0f, 0.5f)), turnedPlain));
}
