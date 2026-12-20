// SPDX-License-Identifier: MPL-2.0
/// @file DiligentRenderBackendDepthOfFieldGpuTests.cpp
/// @brief GPU tests for depth of field: stripes at the focus stay sharp
///        while those far behind blur, and the other way round when the
///        focus moves; a wider aperture blurs more; a blurred background
///        does not run over a sharp object in front of it while a blurred
///        object in front spreads over what is behind; and without the
///        lens, the quality or a tone mapper the frame stays as it was.

#include "DiligentGpuTestFixture.h"

#include <cmath>
#include <cstdint>

using namespace SagaEngine::Render::Backend;
using namespace SagaEngine::Render::Scene;
namespace EngineRender = SagaEngine::Render;
namespace Math = SagaEngine::Math;
namespace Quality = SagaEngine::Render::Quality;

namespace
{

constexpr float kNear = 3.0f;
constexpr float kFar = 15.0f;

[[nodiscard]] Camera StraightAhead()
{
    Camera camera{};
    camera.position = {0.0f, 0.0f, 0.0f};
    camera.view = Math::Mat4::LookAtRH(camera.position, {0.0f, 0.0f, -1.0f}, {0.0f, 1.0f, 0.0f});
    camera.projection = Math::Mat4::PerspectiveRH_ZO(0.8f, 4.0f / 3.0f, 0.1f, 100.0f);
    camera.RecomputeViewProj();
    camera.RecomputeFrustum();
    return camera;
}

/// The screen column and row where `camera` sees `world`.
void ScreenAt(
    const RenderFrameCapture& capture, const Camera& camera, Math::Vec3 world, int& x, int& y)
{
    const auto clip = camera.viewProj.TransformPointHomogeneous(world);
    x = static_cast<int>((clip[0] / clip[3] * 0.5f + 0.5f) * float(capture.width));
    y = static_cast<int>((0.5f - clip[1] / clip[3] * 0.5f) * float(capture.height));
}

[[nodiscard]] float Light(const RenderFrameCapture& capture, int x, int y)
{
    return SagaTests::Render::Luminance(SagaTests::Render::PixelAt(
        capture, static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y)));
}

/// How much the light changes from pixel to pixel along a row, summed
/// over columns `from` to `to`: sharp stripes change a lot, blurred ones
/// little.
[[nodiscard]] float Contrast(const RenderFrameCapture& capture, int row, int from, int to)
{
    float sum = 0.0f;
    for (int x = from; x < to; ++x)
        sum += std::abs(Light(capture, x + 1, row) - Light(capture, x, row));
    return sum;
}

[[nodiscard]] bool SameFrame(const RenderFrameCapture& a, const RenderFrameCapture& b)
{
    return a.width == b.width && a.height == b.height && a.pixels == b.pixels;
}

} // namespace

class DiligentDepthOfFieldGPU : public DiligentGPU
{
protected:
    void SetUp() override
    {
        DiligentGPU::SetUp();
        m_Cube = m_Backend.CreateMesh(SagaTests::Render::BuildIndexedCubeMeshAsset());
        m_White = CreateSolidMaterial(831u,
                                      {255u, 255u, 255u, 255u},
                                      &m_WhiteTexture,
                                      EngineRender::OpaqueShadingModel::Unlit);
        m_Dark = CreateSolidMaterial(
            832u, {20u, 20u, 20u, 255u}, &m_DarkTexture, EngineRender::OpaqueShadingModel::Unlit);
        UseQuality(true, 32u);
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

    void UseQuality(bool enabled, std::uint32_t samples, bool halfResolution = true)
    {
        auto settings = Quality::MakeRenderQualitySettings(Quality::RenderQualityPreset::High);
        settings.antiAliasing.mode = Quality::AntiAliasingMode::Off;
        settings.bloom.enabled = false;
        settings.depthOfField.enabled = enabled;
        settings.depthOfField.samples = samples;
        settings.depthOfField.halfResolution = halfResolution;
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
    }

    /// White stripes on a dark wall at `distance`, filling the left or the
    /// right half of the view.
    void AddStripes(RenderView& view, float distance, bool left) const
    {
        const float halfWidth = distance * 0.42f * (4.0f / 3.0f);
        const float stripe = distance * 0.02f;
        const float from = left ? -halfWidth : 0.0f;
        const float to = left ? 0.0f : halfWidth;
        AddBox(view,
               m_Dark,
               {(from + to) * 0.5f, 0.0f, -distance - 0.05f},
               {to - from, distance, 0.1f});
        for (float x = from + stripe; x < to - stripe; x += 2.0f * stripe)
            AddBox(view, m_White, {x, 0.0f, -distance + 0.02f}, {stripe, distance, 0.02f});
    }

    [[nodiscard]] RenderView TwoWalls() const
    {
        RenderView view{};
        AddStripes(view, kNear, true);
        AddStripes(view, kFar, false);
        view.environment.post.toneMapper = ToneMapper::Aces;
        view.environment.post.exposure = 1.0f;
        return view;
    }

    static void Focus(RenderView& view, float distance, float fStop)
    {
        view.environment.post.depthOfField.enabled = true;
        view.environment.post.depthOfField.focusDistance = distance;
        view.environment.post.depthOfField.fStop = fStop;
        // A long lens, so the blur is many pixels wide on the small test
        // window.
        view.environment.post.depthOfField.focalLengthMm = 100.0f;
    }

    EngineRender::World::MeshId m_Cube = EngineRender::World::MeshId::kInvalid;
    EngineRender::World::MaterialId m_White = EngineRender::World::MaterialId::kInvalid;
    EngineRender::World::MaterialId m_Dark = EngineRender::World::MaterialId::kInvalid;
    EngineRender::TextureHandle m_WhiteTexture = EngineRender::TextureHandle::kInvalid;
    EngineRender::TextureHandle m_DarkTexture = EngineRender::TextureHandle::kInvalid;
};

TEST_F(DiligentDepthOfFieldGPU, WhatLiesAtTheFocusStaysSharpAndTheRestBlurs)
{
    const auto camera = StraightAhead();
    auto view = TwoWalls();
    const auto sharp = RenderAndCapture(camera, view);
    const int row = static_cast<int>(sharp.height / 2u);
    const int middle = static_cast<int>(sharp.width / 2u);
    const int last = static_cast<int>(sharp.width) - 4;
    const float nearSharp = Contrast(sharp, row, 4, middle - 4);
    const float farSharp = Contrast(sharp, row, middle + 4, last);
    ASSERT_GT(nearSharp, 500.0f);
    ASSERT_GT(farSharp, 500.0f);

    Focus(view, kNear, 1.4f);
    const auto nearFocus = RenderAndCapture(camera, view);
    const auto diag = m_Backend.LastFrameDiagnostics();
    EXPECT_EQ(diag.depthOfFieldPassExecuted, 1u);
    EXPECT_EQ(diag.depthOfFieldWidth, (sharp.width + 1u) / 2u);
    EXPECT_GT(Contrast(nearFocus, row, 4, middle - 4), 0.9f * nearSharp);
    EXPECT_LT(Contrast(nearFocus, row, middle + 4, last), 0.4f * farSharp);

    Focus(view, kFar, 1.4f);
    const auto farFocus = RenderAndCapture(camera, view);
    EXPECT_LT(Contrast(farFocus, row, 4, middle - 4), 0.4f * nearSharp);
    EXPECT_GT(Contrast(farFocus, row, middle + 4, last), 0.9f * farSharp);
}

TEST_F(DiligentDepthOfFieldGPU, AWiderApertureBlursMore)
{
    const auto camera = StraightAhead();
    auto view = TwoWalls();
    const int row = 120;
    Focus(view, kNear, 8.0f);
    const auto narrow = RenderAndCapture(camera, view);
    const int middle = static_cast<int>(narrow.width / 2u);
    const int last = static_cast<int>(narrow.width) - 4;
    Focus(view, kNear, 2.0f);
    const auto wide = RenderAndCapture(camera, view);
    EXPECT_LT(Contrast(wide, row, middle + 4, last),
              0.8f * Contrast(narrow, row, middle + 4, last));
}

TEST_F(DiligentDepthOfFieldGPU, ABlurredBackgroundStaysBehindASharpObject)
{
    // A white block in focus in front of far stripes: right beside its
    // edge, inside it, it stays white, and so it does a little out of
    // focus; far out of focus in front of sharp stripes, it spreads past
    // its edge.
    const auto camera = StraightAhead();
    RenderView view{};
    AddStripes(view, kFar, true);
    AddStripes(view, kFar, false);
    AddBox(view, m_White, {-1.5f, 0.0f, -kNear}, {2.0f, 1.0f, 0.1f});
    view.environment.post.toneMapper = ToneMapper::Aces;
    const auto plain = RenderAndCapture(camera, view);
    int edge = 0;
    int row = 0;
    ScreenAt(plain, camera, {-0.5f, 0.0f, -kNear}, edge, row);
    const float inside = Light(plain, edge - 3, row);

    Focus(view, kNear, 1.4f);
    const auto blockInFocus = RenderAndCapture(camera, view);
    EXPECT_NEAR(Light(blockInFocus, edge - 3, row), inside, 0.05f * inside + 2.0f);

    // A little out of focus, the block blurs a couple of pixels, and the
    // far stripes, blurred much more, still do not reach into it.
    Focus(view, 3.3f, 1.4f);
    const auto blockSoft = RenderAndCapture(camera, view);
    EXPECT_NEAR(Light(blockSoft, edge - 2, row), inside, 0.02f * inside);

    Focus(view, kFar, 1.4f);
    const auto blockBlurred = RenderAndCapture(camera, view);
    // Past the block's edge the stripes are sharp, but the block's blur
    // covers them: summed over a few pixels there, light rises.
    float before = 0.0f;
    float after = 0.0f;
    for (int x = edge + 2; x < edge + 8; ++x)
    {
        before += Light(plain, x, row);
        after += Light(blockBlurred, x, row);
    }
    EXPECT_GT(after, 1.3f * before) << after << " vs " << before;
}

TEST_F(DiligentDepthOfFieldGPU, WithoutTheLensTheQualityOrATonemapperNothingChanges)
{
    const auto camera = StraightAhead();
    auto view = TwoWalls();
    const auto plain = RenderAndCapture(camera, view);

    // The lens off.
    view.environment.post.depthOfField.focusDistance = kNear;
    EXPECT_TRUE(SameFrame(RenderAndCapture(camera, view), plain));
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().depthOfFieldPassExecuted, 0u);

    // The quality off.
    Focus(view, kNear, 1.4f);
    UseQuality(false, 32u);
    EXPECT_TRUE(SameFrame(RenderAndCapture(camera, view), plain));
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().depthOfFieldPassExecuted, 0u);

    // No tone mapper: the scene is drawn straight into the back buffer.
    UseQuality(true, 32u);
    auto direct = view;
    direct.environment.post.toneMapper = ToneMapper::None;
    auto directPlain = direct;
    directPlain.environment.post.depthOfField.enabled = false;
    const auto expected = RenderAndCapture(camera, directPlain);
    EXPECT_TRUE(SameFrame(RenderAndCapture(camera, direct), expected));
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().depthOfFieldPassExecuted, 0u);

    // At full size the blur is gathered at the scene's size.
    UseQuality(true, 32u, false);
    (void)RenderAndCapture(camera, view);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().depthOfFieldWidth, plain.width);
}
