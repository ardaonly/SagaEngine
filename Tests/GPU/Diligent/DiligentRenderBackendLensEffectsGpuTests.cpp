// SPDX-License-Identifier: MPL-2.0
/// @file DiligentRenderBackendLensEffectsGpuTests.cpp
/// @brief GPU tests for the lens effects: at zero they change nothing; a
///        vignette darkens the corners and leaves the centre; grain varies
///        the pixels, keeps the average and changes each frame; chromatic
///        aberration spreads red outwards and blue inwards at the edges and
///        leaves the centre; and without a tone mapper nothing is added.

#include "DiligentGpuTestFixture.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>

using namespace SagaEngine::Render::Backend;
using namespace SagaEngine::Render::Scene;
namespace EngineRender = SagaEngine::Render;
namespace Math = SagaEngine::Math;
namespace Quality = SagaEngine::Render::Quality;

namespace
{

[[nodiscard]] Camera StraightAhead()
{
    Camera camera{};
    camera.view = Math::Mat4::LookAtRH({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f}, {0.0f, 1.0f, 0.0f});
    camera.projection = Math::Mat4::PerspectiveRH_ZO(0.8f, 4.0f / 3.0f, 0.1f, 100.0f);
    camera.RecomputeViewProj();
    camera.RecomputeFrustum();
    return camera;
}

[[nodiscard]] bool SameFrame(const RenderFrameCapture& a, const RenderFrameCapture& b)
{
    return a.width == b.width && a.height == b.height && a.pixels == b.pixels;
}

[[nodiscard]] float Light(const RenderFrameCapture& capture, std::uint32_t x, std::uint32_t y)
{
    return SagaTests::Render::Luminance(SagaTests::Render::PixelAt(capture, x, y));
}

/// The average light of the pixels in the middle half of the frame, and how
/// far they spread around it.
struct Spread
{
    float mean = 0.0f;
    float deviation = 0.0f;
};

[[nodiscard]] Spread SpreadOf(const RenderFrameCapture& capture)
{
    double sum = 0.0;
    double squares = 0.0;
    std::size_t count = 0;
    for (std::uint32_t y = capture.height / 4u; y < capture.height * 3u / 4u; ++y)
    {
        for (std::uint32_t x = capture.width / 4u; x < capture.width * 3u / 4u; ++x)
        {
            const double light = Light(capture, x, y);
            sum += light;
            squares += light * light;
            ++count;
        }
    }
    const double mean = sum / double(count);
    return {static_cast<float>(mean),
            static_cast<float>(std::sqrt(std::max(squares / double(count) - mean * mean, 0.0)))};
}

} // namespace

class DiligentLensEffectsGPU : public DiligentGPU
{
protected:
    void SetUp() override
    {
        DiligentGPU::SetUp();
        m_Cube = m_Backend.CreateMesh(SagaTests::Render::BuildIndexedCubeMeshAsset());
        m_Grey = CreateSolidMaterial(871u,
                                     {150u, 150u, 150u, 255u},
                                     &m_GreyTexture,
                                     EngineRender::OpaqueShadingModel::Unlit);
        m_White = CreateSolidMaterial(872u,
                                      {255u, 255u, 255u, 255u},
                                      &m_WhiteTexture,
                                      EngineRender::OpaqueShadingModel::Unlit);
        m_Dark = CreateSolidMaterial(
            873u, {10u, 10u, 10u, 255u}, &m_DarkTexture, EngineRender::OpaqueShadingModel::Unlit);
        auto settings = Quality::MakeRenderQualitySettings(Quality::RenderQualityPreset::High);
        settings.antiAliasing.mode = Quality::AntiAliasingMode::Off;
        settings.bloom.enabled = false;
        m_Backend.SetQualitySettings(settings);
    }

    void TearDown() override
    {
        for (const auto material : {m_Grey, m_White, m_Dark})
            m_Backend.DestroyMaterial(material);
        for (const auto texture : {m_GreyTexture, m_WhiteTexture, m_DarkTexture})
            m_Backend.DestroyTexture(texture);
        m_Backend.DestroyMesh(m_Cube);
        DiligentGPU::TearDown();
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

    /// An even grey wall filling the view.
    [[nodiscard]] RenderView Wall(const LensEffectsData& lens,
                                  ToneMapper toneMapper = ToneMapper::Aces) const
    {
        RenderView view{};
        AddBox(view, m_Grey, {0.0f, 0.0f, -10.0f}, {40.0f, 30.0f, 0.1f});
        view.environment.post.toneMapper = toneMapper;
        view.environment.post.lens = lens;
        return view;
    }

    /// A dark wall with white bars across the middle row: one in the
    /// middle and one near the right edge.
    [[nodiscard]] RenderView Bars(const LensEffectsData& lens) const
    {
        RenderView view{};
        AddBox(view, m_Dark, {0.0f, 0.0f, -10.0f}, {40.0f, 30.0f, 0.1f});
        AddBox(view, m_White, {0.0f, 0.0f, -5.0f}, {0.4f, 6.0f, 0.1f});
        AddBox(view, m_White, {2.3f, 0.0f, -5.0f}, {0.3f, 6.0f, 0.1f});
        view.environment.post.toneMapper = ToneMapper::Aces;
        view.environment.post.lens = lens;
        return view;
    }

    EngineRender::World::MeshId m_Cube = EngineRender::World::MeshId::kInvalid;
    EngineRender::World::MaterialId m_Grey = EngineRender::World::MaterialId::kInvalid;
    EngineRender::World::MaterialId m_White = EngineRender::World::MaterialId::kInvalid;
    EngineRender::World::MaterialId m_Dark = EngineRender::World::MaterialId::kInvalid;
    EngineRender::TextureHandle m_GreyTexture = EngineRender::TextureHandle::kInvalid;
    EngineRender::TextureHandle m_WhiteTexture = EngineRender::TextureHandle::kInvalid;
    EngineRender::TextureHandle m_DarkTexture = EngineRender::TextureHandle::kInvalid;
};

TEST_F(DiligentLensEffectsGPU, AtZeroNothingChanges)
{
    const auto camera = StraightAhead();
    const auto plain = RenderAndCapture(camera, Wall({}));
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().lensEffectsApplied, 0u);
    EXPECT_TRUE(SameFrame(RenderAndCapture(camera, Wall({})), plain));
    EXPECT_TRUE(SameFrame(RenderAndCapture(camera, Bars({})), RenderAndCapture(camera, Bars({}))));
}

TEST_F(DiligentLensEffectsGPU, AVignetteDarkensTheCornersAndLeavesTheCentre)
{
    const auto camera = StraightAhead();
    const auto plain = RenderAndCapture(camera, Wall({}));
    LensEffectsData lens{};
    lens.vignette = 1.0f;
    const auto full = RenderAndCapture(camera, Wall(lens));
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().lensEffectsApplied, 1u);
    lens.vignette = 0.5f;
    const auto half = RenderAndCapture(camera, Wall(lens));

    const std::uint32_t cx = kWidth / 2u;
    const std::uint32_t cy = kHeight / 2u;
    const float centre = Light(plain, cx, cy);
    EXPECT_NEAR(Light(full, cx, cy), centre, 1.5f);
    // A corner, the middle of the right edge and half way out from the
    // centre: the further out, the darker, and a full vignette darker than
    // a half one.
    const float corner = Light(full, 1u, 1u);
    const float edge = Light(full, kWidth - 2u, cy);
    const float between = Light(full, cx + kWidth / 4u, cy + kHeight / 4u);
    EXPECT_NEAR(Light(plain, 1u, 1u), centre, 1.5f);
    EXPECT_LT(corner, 0.6f * centre) << corner << " vs " << centre;
    EXPECT_LT(corner, edge - 5.0f);
    EXPECT_LT(edge, between - 5.0f);
    EXPECT_LT(between, centre - 2.0f);
    const float halfCorner = Light(half, 1u, 1u);
    EXPECT_GT(halfCorner, corner + 5.0f);
    EXPECT_LT(halfCorner, centre - 5.0f);
    // Left and right, top and bottom alike.
    EXPECT_NEAR(Light(full, kWidth - 2u, kHeight - 2u), corner, 1.5f);
    EXPECT_NEAR(Light(full, 1u, cy), edge, 1.5f);
}

TEST_F(DiligentLensEffectsGPU, GrainVariesThePixelsKeepsTheAverageAndMovesEachFrame)
{
    const auto camera = StraightAhead();
    const auto plain = SpreadOf(RenderAndCapture(camera, Wall({})));
    ASSERT_LT(plain.deviation, 0.5f);

    LensEffectsData lens{};
    lens.grain = 1.0f;
    const auto first = RenderAndCapture(camera, Wall(lens));
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().lensEffectsApplied, 1u);
    const auto second = RenderAndCapture(camera, Wall(lens));
    const auto grainy = SpreadOf(first);
    EXPECT_GT(grainy.deviation, 4.0f) << grainy.deviation;
    EXPECT_NEAR(grainy.mean, plain.mean, 1.0f);
    EXPECT_FALSE(SameFrame(first, second));

    lens.grain = 0.25f;
    const auto light = SpreadOf(RenderAndCapture(camera, Wall(lens)));
    EXPECT_GT(light.deviation, 0.5f);
    EXPECT_LT(light.deviation, 0.5f * grainy.deviation);
}

TEST_F(DiligentLensEffectsGPU, ChromaticAberrationSpreadsRedOutAndBlueInAtTheEdges)
{
    const auto camera = StraightAhead();
    const auto plain = RenderAndCapture(camera, Bars({}));
    LensEffectsData lens{};
    lens.chromaticAberration = 1.0f;
    const auto split = RenderAndCapture(camera, Bars(lens));
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().lensEffectsApplied, 1u);

    // The bar near the right edge, as drawn.
    const std::uint32_t row = kHeight / 2u;
    std::uint32_t right = kWidth - 1u;
    while (right > kWidth / 2u && Light(plain, right, row) < 128.0f)
        --right;
    std::uint32_t left = right;
    while (left > kWidth / 2u && Light(plain, left - 1u, row) > 128.0f)
        --left;
    ASSERT_GT(right, left + 3u);
    ASSERT_LT(right + 3u, kWidth);

    // Just outside its outer edge red reaches out without blue; just inside
    // its inner edge blue reaches in without red.
    const auto outside = SagaTests::Render::PixelAt(split, right + 1u, row);
    const auto inside = SagaTests::Render::PixelAt(split, left - 1u, row);
    EXPECT_GT(int(outside.r), int(outside.b) + 40) << int(outside.r) << " " << int(outside.b);
    EXPECT_GT(int(inside.b), int(inside.r) + 40) << int(inside.b) << " " << int(inside.r);
    const auto plainOutside = SagaTests::Render::PixelAt(plain, right + 1u, row);
    EXPECT_LT(std::abs(int(plainOutside.r) - int(plainOutside.b)), 3);

    // The bar in the middle barely moves.
    for (std::uint32_t x = kWidth / 2u - 8u; x < kWidth / 2u + 8u; ++x)
    {
        const auto a = SagaTests::Render::PixelAt(plain, x, row);
        const auto b = SagaTests::Render::PixelAt(split, x, row);
        EXPECT_LE(std::abs(int(a.r) - int(b.r)), 40) << x;
        EXPECT_LE(std::abs(int(a.b) - int(b.b)), 40) << x;
    }
}

TEST_F(DiligentLensEffectsGPU, WithoutAToneMapperNothingIsAdded)
{
    const auto camera = StraightAhead();
    const auto plain = RenderAndCapture(camera, Wall({}, ToneMapper::None));
    LensEffectsData lens{};
    lens.vignette = 1.0f;
    lens.grain = 1.0f;
    lens.chromaticAberration = 1.0f;
    EXPECT_TRUE(SameFrame(RenderAndCapture(camera, Wall(lens, ToneMapper::None)), plain));
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().lensEffectsApplied, 0u);
}
