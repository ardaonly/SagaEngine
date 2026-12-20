// SPDX-License-Identifier: MPL-2.0
/// @file DiligentRenderBackendBloomGpuTests.cpp
/// @brief GPU tests for bloom: which presets run it and with how many
///        levels, that a bright object glows most into its surroundings, that an even image keeps its brightness, and that
///        a frame without bloom is the one drawn before it existed.

#include "DiligentGpuTestFixture.h"

#include <array>
#include <cstdint>

using namespace SagaEngine::Render::Backend;
using namespace SagaEngine::Render::Scene;
namespace EngineRender = SagaEngine::Render;
namespace Quality = SagaEngine::Render::Quality;
using Quality::RenderQualityPreset;
using SagaEngine::Math::Mat4;

namespace
{

constexpr float kIntensity = 0.2f;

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

[[nodiscard]] Quality::RenderQualitySettings HighWithBloom(bool enabled)
{
    auto settings = Quality::MakeRenderQualitySettings(RenderQualityPreset::High);
    settings.bloom.enabled = enabled;
    // Frames are compared one with another, so nothing may carry over from
    // the frame before: temporal anti-aliasing would.
    settings.antiAliasing.mode = Quality::AntiAliasingMode::Smaa;
    return settings;
}

} // namespace

class DiligentBloomGPU : public DiligentGPU
{
protected:
    void SetUp() override
    {
        DiligentGPU::SetUp();
        m_Cube = m_Backend.CreateMesh(SagaTests::Render::BuildIndexedCubeMeshAsset());
        m_Quad = m_Backend.CreateMesh(SagaTests::Render::BuildQuadMeshAsset(10.0f, -1.0f));
        m_Wall = CreateSolidMaterial(801u, {40u, 40u, 40u, 255u}, &m_WallTexture);

        // An unlit black surface that gives off light twenty times brighter
        // than white.
        const auto pixels = SagaTests::Render::SolidTexturePixels({0u, 0u, 0u, 255u});
        m_LampTexture = m_Backend.CreateTexture(1u, 1u, pixels.data());
        auto lamp = SagaTests::Render::MakeMaterial(802u, m_LampTexture);
        lamp.emissive = {1.0f, 0.8f, 0.5f, 20.0f};
        m_Lamp = m_Backend.CreateMaterial(lamp);
    }

    void TearDown() override
    {
        m_Backend.DestroyMaterial(m_Lamp);
        m_Backend.DestroyMaterial(m_Wall);
        m_Backend.DestroyTexture(m_LampTexture);
        m_Backend.DestroyTexture(m_WallTexture);
        m_Backend.DestroyMesh(m_Quad);
        m_Backend.DestroyMesh(m_Cube);
        DiligentGPU::TearDown();
    }

    /// A dark wall that fills the frame and, when `lamp` is set, a bright
    /// cube in front of it in the middle.
    [[nodiscard]] RenderView MakeLampView(float intensity, bool lamp = true) const
    {
        RenderView view{};
        DrawItem wall{};
        wall.mesh = m_Quad;
        wall.material = m_Wall;
        view.drawItems.push_back(wall);
        if (lamp)
        {
            DrawItem cube{};
            cube.mesh = m_Cube;
            cube.material = m_Lamp;
            view.drawItems.push_back(cube);
        }
        view.environment.post.toneMapper = ToneMapper::Aces;
        view.environment.post.bloomIntensity = intensity;
        return view;
    }

    RenderFrameCapture RenderWith(const Quality::RenderQualitySettings& settings,
                                  const RenderView& view)
    {
        m_Backend.SetQualitySettings(settings);
        return RenderAndCapture(SagaTests::Render::MakeCamera(), view);
    }

    EngineRender::World::MeshId m_Cube = EngineRender::World::MeshId::kInvalid;
    EngineRender::World::MeshId m_Quad = EngineRender::World::MeshId::kInvalid;
    EngineRender::World::MaterialId m_Wall = EngineRender::World::MaterialId::kInvalid;
    EngineRender::World::MaterialId m_Lamp = EngineRender::World::MaterialId::kInvalid;
    EngineRender::TextureHandle m_WallTexture = EngineRender::TextureHandle::kInvalid;
    EngineRender::TextureHandle m_LampTexture = EngineRender::TextureHandle::kInvalid;
};

TEST_F(DiligentBloomGPU, EveryPresetButLowRunsItWithItsLevels)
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
        (void)RenderWith(Quality::MakeRenderQualitySettings(preset), MakeLampView(kIntensity));
        const auto diag = m_Backend.LastFrameDiagnostics();
        EXPECT_EQ(diag.bloomPassExecuted, preset == RenderQualityPreset::Low ? 0u : 1u);
        const std::uint32_t levels = preset == RenderQualityPreset::Low      ? 0u
                                     : preset == RenderQualityPreset::Medium ? 4u
                                                                             : 6u;
        EXPECT_EQ(diag.bloomLevels, levels);
    }
}

TEST_F(DiligentBloomGPU, ABrightCubeGlowsIntoItsSurroundings)
{
    const auto off = RenderWith(HighWithBloom(true), MakeLampView(0.0f));
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().bloomPassExecuted, 0u);
    const auto on = RenderWith(HighWithBloom(true), MakeLampView(kIntensity));
    ASSERT_EQ(m_Backend.LastFrameDiagnostics().bloomPassExecuted, 1u);

    // Just right of the cube the dark wall lights up; a far corner gets
    // only a faint share of the glow.
    constexpr std::uint32_t kBesideX = kWidth / 2u + 56u;
    constexpr std::uint32_t kMiddleY = kHeight / 2u;
    const float besideOff = SagaTests::Render::AverageRegionLuminance(off, kBesideX, kMiddleY, 1u);
    const float besideOn = SagaTests::Render::AverageRegionLuminance(on, kBesideX, kMiddleY, 1u);
    EXPECT_GT(besideOn, besideOff + 15.0f) << "off " << besideOff << ", on " << besideOn;

    const float cornerOff = SagaTests::Render::AverageRegionLuminance(off, 4u, 4u, 1u);
    const float cornerOn = SagaTests::Render::AverageRegionLuminance(on, 4u, 4u, 1u);
    EXPECT_GE(cornerOn, cornerOff);
    EXPECT_LT(cornerOn - cornerOff, (besideOn - besideOff) * 0.25f);
}

TEST_F(DiligentBloomGPU, AnEvenImageKeepsItsBrightness)
{
    // With nothing brighter than the rest, full bloom only blurs the wall
    // into itself.
    auto full = Quality::MakeRenderQualitySettings(RenderQualityPreset::High);
    const auto off = RenderWith(full, MakeLampView(0.0f, false));
    const auto on = RenderWith(full, MakeLampView(1.0f, false));
    ASSERT_EQ(m_Backend.LastFrameDiagnostics().bloomPassExecuted, 1u);
    EXPECT_TRUE(
        SagaTests::Render::ColorNear(SagaTests::Render::PixelAt(on, kWidth / 2u, kHeight / 2u),
                                     SagaTests::Render::PixelAt(off, kWidth / 2u, kHeight / 2u),
                                     2));
}

TEST_F(DiligentBloomGPU, WithoutBloomTheFrameIsTheSame)
{
    // Off in the quality, or at zero intensity, the frame is drawn exactly
    // as before bloom existed.
    const auto zero = RenderWith(HighWithBloom(true), MakeLampView(0.0f));
    const auto qualityOff = RenderWith(HighWithBloom(false), MakeLampView(kIntensity));
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().bloomPassExecuted, 0u);
    EXPECT_EQ(CountDiffering(zero, qualityOff, 0), 0u);
}

TEST_F(DiligentBloomGPU, SwitchingOffAndBackOnDrawsTheSameFrame)
{
    const auto first = RenderWith(HighWithBloom(true), MakeLampView(kIntensity));
    (void)RenderWith(HighWithBloom(false), MakeLampView(kIntensity));
    // Off gives the levels back; turning it on again rebuilds them.
    const auto again = RenderWith(HighWithBloom(true), MakeLampView(kIntensity));
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().bloomPassExecuted, 1u);
    EXPECT_EQ(CountDiffering(first, again, 0), 0u);
}

TEST_F(DiligentBloomGPU, WithoutToneMappingItDoesNotRun)
{
    auto view = MakeLampView(kIntensity);
    view.environment.post.toneMapper = ToneMapper::None;
    (void)RenderWith(HighWithBloom(true), view);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().bloomPassExecuted, 0u);
}
