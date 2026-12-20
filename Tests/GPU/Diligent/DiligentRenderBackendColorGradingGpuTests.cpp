// SPDX-License-Identifier: MPL-2.0
/// @file DiligentRenderBackendColorGradingGpuTests.cpp
/// @brief GPU tests for colour grading: neutral grading changes nothing and
///        grading off leaves the frame as it was; a warm white balance
///        cools the image and a cool one warms it, and the tint moves it
///        between green and magenta; saturation and contrast act around
///        grey; the slope, offset and power act per channel; an identity
///        look table changes nothing, an inverting one inverts the display
///        colour, its intensity mixes it in and a missing one is skipped;
///        and without a tone mapper nothing is graded.

#include "DiligentGpuTestFixture.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <vector>

using namespace SagaEngine::Render::Backend;
using namespace SagaEngine::Render::Scene;
namespace EngineRender = SagaEngine::Render;
namespace Math = SagaEngine::Math;
namespace Quality = SagaEngine::Render::Quality;

namespace
{

/// The four patches across the view, left to right.
enum Patch : int
{
    kGrey = 0,   ///< about middle grey
    kColour = 1, ///< an orange red
    kDark = 2,
    kBright = 3,
};

[[nodiscard]] Camera StraightAhead()
{
    Camera camera{};
    camera.view = Math::Mat4::LookAtRH({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f}, {0.0f, 1.0f, 0.0f});
    camera.projection = Math::Mat4::PerspectiveRH_ZO(0.8f, 4.0f / 3.0f, 0.1f, 100.0f);
    camera.RecomputeViewProj();
    camera.RecomputeFrustum();
    return camera;
}

[[nodiscard]] SagaTests::Render::Rgba8 At(const RenderFrameCapture& capture, int patch)
{
    return SagaTests::Render::PixelAt(
        capture,
        static_cast<std::uint32_t>((static_cast<float>(patch) + 0.5f) * capture.width / 4.0f),
        capture.height / 2u);
}

/// The largest difference of any channel of any pixel.
[[nodiscard]] int Largest(const RenderFrameCapture& a, const RenderFrameCapture& b)
{
    int largest = 0;
    for (std::size_t i = 0; i < a.pixels.size() && i < b.pixels.size(); ++i)
    {
        if (i % 4u == 3u)
            continue;
        largest = std::max(largest, std::abs(int(a.pixels[i]) - int(b.pixels[i])));
    }
    return largest;
}

[[nodiscard]] bool SameFrame(const RenderFrameCapture& a, const RenderFrameCapture& b)
{
    return a.width == b.width && a.height == b.height && a.pixels == b.pixels;
}

/// A look table of `size` squares that turns each display colour into
/// `map` of it.
template <typename Map>
[[nodiscard]] std::vector<std::uint8_t> LookTable(std::uint32_t size, Map map)
{
    std::vector<std::uint8_t> texels(static_cast<std::size_t>(size) * size * size * 4u);
    const float top = static_cast<float>(size - 1u);
    for (std::uint32_t b = 0; b < size; ++b)
        for (std::uint32_t g = 0; g < size; ++g)
            for (std::uint32_t r = 0; r < size; ++r)
            {
                const auto out = map(std::array<float, 3>{r / top, g / top, b / top});
                auto* texel =
                    &texels[(static_cast<std::size_t>(g) * size * size + b * size + r) * 4u];
                for (int c = 0; c < 3; ++c)
                    texel[c] = static_cast<std::uint8_t>(
                        std::lround(std::clamp(out[c], 0.0f, 1.0f) * 255.0f));
                texel[3] = 255u;
            }
    return texels;
}

} // namespace

class DiligentColorGradingGPU : public DiligentGPU
{
protected:
    void SetUp() override
    {
        DiligentGPU::SetUp();
        m_Cube = m_Backend.CreateMesh(SagaTests::Render::BuildIndexedCubeMeshAsset());
        const std::array<SagaTests::Render::Rgba8, 4> colours{{{118u, 118u, 118u, 255u},
                                                               {200u, 90u, 40u, 255u},
                                                               {40u, 40u, 40u, 255u},
                                                               {240u, 240u, 240u, 255u}}};
        for (std::size_t i = 0; i < colours.size(); ++i)
            m_Materials[i] = CreateSolidMaterial(851u + i, colours[i], &m_Textures[i]);
        auto settings = Quality::MakeRenderQualitySettings(Quality::RenderQualityPreset::High);
        settings.antiAliasing.mode = Quality::AntiAliasingMode::Off;
        settings.bloom.enabled = false;
        m_Backend.SetQualitySettings(settings);
    }

    void TearDown() override
    {
        for (std::size_t i = 0; i < m_Materials.size(); ++i)
        {
            m_Backend.DestroyMaterial(m_Materials[i]);
            m_Backend.DestroyTexture(m_Textures[i]);
        }
        m_Backend.DestroyMesh(m_Cube);
        DiligentGPU::TearDown();
    }

    /// The four patches filling the view, graded as `grading` says.
    [[nodiscard]] RenderView Patches(const ColorGradingData& grading = {}) const
    {
        RenderView view{};
        const float halfWidth = 5.0f * std::tan(0.4f) * (4.0f / 3.0f);
        const float width = halfWidth / 2.0f;
        for (int i = 0; i < 4; ++i)
        {
            DrawItem patch{};
            patch.mesh = m_Cube;
            patch.material = m_Materials[static_cast<std::size_t>(i)];
            patch.model = Math::Mat4::FromTranslation(
                              {-halfWidth + width * (static_cast<float>(i) + 0.5f), 0.0f, -5.0f}) *
                          Math::Mat4::FromScale({width, 6.0f, 0.1f});
            view.drawItems.push_back(patch);
        }
        view.environment.post.toneMapper = ToneMapper::Aces;
        view.environment.post.colorGrading = grading;
        return view;
    }

    [[nodiscard]] RenderFrameCapture Graded(const ColorGradingData& grading)
    {
        return RenderAndCapture(StraightAhead(), Patches(grading));
    }

    [[nodiscard]] static ColorGradingData On()
    {
        ColorGradingData grading{};
        grading.enabled = true;
        return grading;
    }

    [[nodiscard]] EngineRender::TextureHandle Upload(const std::vector<std::uint8_t>& texels,
                                                     std::uint32_t size)
    {
        EngineRender::Backend::TextureUploadDesc desc{};
        desc.width = size * size;
        desc.height = size;
        desc.rgba = texels.data();
        desc.colorSpace = EngineRender::Backend::TextureColorSpace::Linear;
        desc.generateMips = false;
        return m_Backend.BackendInterface().UploadTexture(desc);
    }

    EngineRender::World::MeshId m_Cube = EngineRender::World::MeshId::kInvalid;
    std::array<EngineRender::World::MaterialId, 4> m_Materials{};
    std::array<EngineRender::TextureHandle, 4> m_Textures{};
};

TEST_F(DiligentColorGradingGPU, NeutralGradingChangesNothingAndOffIsTheSame)
{
    const auto plain = Graded({});
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().colorGradingApplied, 0u);
    ASSERT_LT(At(plain, kDark).r + 50, At(plain, kBright).r);

    const auto neutral = Graded(On());
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().colorGradingApplied, 1u);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().lookTableApplied, 0u);
    EXPECT_LE(Largest(neutral, plain), 1);

    EXPECT_TRUE(SameFrame(Graded({}), plain));
}

TEST_F(DiligentColorGradingGPU, TheWhiteBalanceCoolsOrWarmsAndTheTintMovesTowardsMagenta)
{
    auto grading = On();
    grading.temperature = 3200.0f;
    const auto cool = At(Graded(grading), kGrey);
    EXPECT_GT(cool.b, cool.r + 15) << int(cool.r) << " " << int(cool.b);

    grading.temperature = 10000.0f;
    const auto warm = At(Graded(grading), kGrey);
    EXPECT_GT(warm.r, warm.b + 10) << int(warm.r) << " " << int(warm.b);

    grading = On();
    grading.tint = 1.0f;
    const auto magenta = At(Graded(grading), kGrey);
    EXPECT_LT(magenta.g + 5, (magenta.r + magenta.b) / 2);
    grading.tint = -1.0f;
    const auto green = At(Graded(grading), kGrey);
    EXPECT_GT(green.g, (green.r + green.b) / 2 + 5);
}

TEST_F(DiligentColorGradingGPU, SaturationAndContrastActAroundGrey)
{
    const auto plain = Graded({});
    auto grading = On();
    grading.saturation = 0.0f;
    const auto grey = At(Graded(grading), kColour);
    EXPECT_LE(std::abs(int(grey.r) - int(grey.g)), 2);
    EXPECT_LE(std::abs(int(grey.g) - int(grey.b)), 2);

    grading.saturation = 1.6f;
    const auto vivid = At(Graded(grading), kColour);
    EXPECT_GT(int(vivid.r) - int(vivid.b),
              int(At(plain, kColour).r) - int(At(plain, kColour).b) + 10);

    // These patches lie above middle grey but the dark one: more contrast
    // takes it down and the others up, less does the opposite.
    grading = On();
    grading.contrast = 2.0f;
    const auto contrasty = Graded(grading);
    EXPECT_LT(At(contrasty, kDark).r + 6, At(plain, kDark).r);
    EXPECT_GT(At(contrasty, kGrey).r, At(plain, kGrey).r + 30);
    EXPECT_GT(At(contrasty, kBright).r, At(plain, kBright).r + 30);
    grading.contrast = 0.5f;
    const auto flat = Graded(grading);
    EXPECT_GT(At(flat, kDark).r, At(plain, kDark).r + 2);
    EXPECT_LT(At(flat, kBright).r + 30, At(plain, kBright).r);
}

TEST_F(DiligentColorGradingGPU, SlopeOffsetAndPowerActPerChannel)
{
    const auto plain = At(Graded({}), kGrey);
    auto grading = On();
    grading.slope = {2.0f, 1.0f, 1.0f};
    const auto redder = At(Graded(grading), kGrey);
    EXPECT_GT(redder.r, plain.r + 30);
    // The tone mapper mixes the channels a little.
    EXPECT_NEAR(redder.g, plain.g, 4);

    grading = On();
    grading.offset = {0.0f, 0.0f, 0.2f};
    const auto bluer = At(Graded(grading), kGrey);
    EXPECT_GT(bluer.b, plain.b + 15);
    EXPECT_NEAR(bluer.r, plain.r, 4);

    grading = On();
    grading.power = {1.0f, 2.0f, 1.0f};
    const auto lessGreen = At(Graded(grading), kGrey);
    EXPECT_LT(lessGreen.g + 20, plain.g);
}

TEST_F(DiligentColorGradingGPU, ALookTableIsReadAfterTheToneMapper)
{
    const auto plain = Graded({});
    const auto identity = Upload(LookTable(16u, [](std::array<float, 3> c) { return c; }), 16u);
    const auto invert = Upload(LookTable(16u,
                                         [](std::array<float, 3> c) {
                                             return std::array<float, 3>{1.0f - c[0],
                                                                         1.0f - c[1],
                                                                         1.0f - c[2]};
                                         }),
                               16u);
    ASSERT_NE(identity, EngineRender::TextureHandle::kInvalid);
    ASSERT_NE(invert, EngineRender::TextureHandle::kInvalid);

    auto grading = On();
    grading.lookTable = identity;
    EXPECT_LE(Largest(Graded(grading), plain), 2);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().lookTableApplied, 1u);

    // The back buffer stores display colour, so the inverted table turns
    // each patch's stored value v into about 255 - v.
    grading.lookTable = invert;
    const auto inverted = Graded(grading);
    for (const int patch : {kGrey, kDark, kBright})
        EXPECT_NEAR(At(inverted, patch).r, 255 - At(plain, patch).r, 4) << "patch " << patch;

    grading.lookTableIntensity = 0.5f;
    const auto half = At(Graded(grading), kDark);
    EXPECT_GT(half.r, At(plain, kDark).r + 20);
    EXPECT_LT(half.r + 20, At(inverted, kDark).r);

    // A table the backend does not hold is skipped.
    m_Backend.DestroyTexture(invert);
    grading.lookTableIntensity = 1.0f;
    EXPECT_LE(Largest(Graded(grading), plain), 1);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().lookTableApplied, 0u);
    m_Backend.DestroyTexture(identity);
}

TEST_F(DiligentColorGradingGPU, WithoutAToneMapperNothingIsGraded)
{
    auto plainView = Patches({});
    plainView.environment.post.toneMapper = ToneMapper::None;
    const auto plain = RenderAndCapture(StraightAhead(), plainView);

    auto grading = On();
    grading.saturation = 0.0f;
    grading.temperature = 3000.0f;
    auto graded = Patches(grading);
    graded.environment.post.toneMapper = ToneMapper::None;
    EXPECT_TRUE(SameFrame(RenderAndCapture(StraightAhead(), graded), plain));
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().colorGradingApplied, 0u);
}
