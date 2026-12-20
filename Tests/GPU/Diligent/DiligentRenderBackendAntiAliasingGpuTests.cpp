// SPDX-License-Identifier: MPL-2.0
/// @file DiligentRenderBackendAntiAliasingGpuTests.cpp
/// @brief GPU tests for SMAA: which presets run it and which run temporal
///        anti-aliasing instead, that it softens a tilted edge, leaves flat
///        areas alone and can be switched off.

#include "DiligentGpuTestFixture.h"

#include <array>
#include <cstdlib>

using namespace SagaEngine::Render::Backend;
using namespace SagaEngine::Render::Scene;
namespace EngineRender = SagaEngine::Render;
namespace Quality = SagaEngine::Render::Quality;
using Quality::RenderQualityPreset;

namespace
{

constexpr std::array kPresets{
    RenderQualityPreset::Low,
    RenderQualityPreset::Medium,
    RenderQualityPreset::High,
    RenderQualityPreset::Ultra,
};

/// Pixels that are neither the black background nor the bright quad: on a
/// hard edge there are almost none, a smoothed edge is full of them.
[[nodiscard]] std::uint32_t CountInBetweenPixels(const RenderFrameCapture& capture)
{
    return SagaTests::Render::CountPixelsMatching(capture, [](SagaTests::Render::Rgba8 c) {
        const float luma = SagaTests::Render::Luminance(c);
        return luma > 30.0f && luma < 150.0f;
    });
}

} // namespace

class DiligentAntiAliasingGPU : public DiligentGPU
{
protected:
    void SetUp() override
    {
        DiligentGPU::SetUp();
        m_Mesh = m_Backend.CreateMesh(SagaTests::Render::BuildQuadMeshAsset(1.0f, 0.0f));
        m_Material = CreateSolidMaterial(601u, {230u, 230u, 230u, 255u}, &m_Texture);
    }

    void TearDown() override
    {
        m_Backend.DestroyMaterial(m_Material);
        m_Backend.DestroyTexture(m_Texture);
        m_Backend.DestroyMesh(m_Mesh);
        DiligentGPU::TearDown();
    }

    /// A bright quad turned about the view axis, so every side is a stair.
    [[nodiscard]] RenderView MakeTiltedView(ToneMapper toneMapper = ToneMapper::Aces)
    {
        const auto tilt = SagaEngine::Math::Quat::FromAxisAngle({0.0f, 0.0f, 1.0f}, 0.35f);
        auto view = MakeSingleDrawView(m_Mesh, m_Material, SagaEngine::Math::Mat4::FromQuat(tilt));
        view.environment.post.toneMapper = toneMapper;
        return view;
    }

    RenderFrameCapture RenderWith(const Quality::RenderQualitySettings& settings,
                                  ToneMapper toneMapper = ToneMapper::Aces)
    {
        m_Backend.SetQualitySettings(settings);
        return RenderAndCapture(SagaTests::Render::MakeCamera(), MakeTiltedView(toneMapper));
    }

    [[nodiscard]] static Quality::RenderQualitySettings HighWithAa(Quality::AntiAliasingMode mode)
    {
        auto settings = Quality::MakeRenderQualitySettings(RenderQualityPreset::High);
        settings.antiAliasing.mode = mode;
        return settings;
    }

    EngineRender::World::MeshId m_Mesh = EngineRender::World::MeshId::kInvalid;
    EngineRender::World::MaterialId m_Material = EngineRender::World::MaterialId::kInvalid;
    EngineRender::TextureHandle m_Texture = EngineRender::TextureHandle::kInvalid;
};

TEST_F(DiligentAntiAliasingGPU, MediumRunsSmaaAndHigherPresetsTemporalAA)
{
    for (const auto preset : kPresets)
    {
        SCOPED_TRACE(static_cast<int>(preset));
        (void)RenderWith(Quality::MakeRenderQualitySettings(preset));
        const auto diag = m_Backend.LastFrameDiagnostics();
        const bool temporal = preset == RenderQualityPreset::High ||
                              preset == RenderQualityPreset::Ultra;
        EXPECT_EQ(diag.toneMapPassExecuted, 1u);
        EXPECT_EQ(diag.smaaPassExecuted, preset == RenderQualityPreset::Medium ? 1u : 0u);
        EXPECT_EQ(diag.temporalAAPassExecuted, temporal ? 1u : 0u);
    }
}

TEST_F(DiligentAntiAliasingGPU, SmaaSoftensATiltedEdge)
{
    const auto hard = RenderWith(HighWithAa(Quality::AntiAliasingMode::Off));
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().smaaPassExecuted, 0u);

    const auto smooth = RenderWith(HighWithAa(Quality::AntiAliasingMode::Smaa));
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().smaaPassExecuted, 1u);

    const auto hardSteps = CountInBetweenPixels(hard);
    const auto smoothSteps = CountInBetweenPixels(smooth);
    EXPECT_GT(smoothSteps, hardSteps + 50u) << "hard " << hardSteps << ", smooth " << smoothSteps;
}

TEST_F(DiligentAntiAliasingGPU, FlatAreasKeepTheirColour)
{
    const auto off = RenderWith(HighWithAa(Quality::AntiAliasingMode::Off));
    const auto on = RenderWith(HighWithAa(Quality::AntiAliasingMode::Smaa));

    // The middle of the quad and a corner of the background have no edge
    // to blend, so SMAA must hand them through untouched.
    constexpr int kTolerance = 1;
    const auto cx = kWidth / 2u;
    const auto cy = kHeight / 2u;
    EXPECT_TRUE(SagaTests::Render::ColorNear(SagaTests::Render::PixelAt(on, cx, cy),
                                             SagaTests::Render::PixelAt(off, cx, cy),
                                             kTolerance));
    EXPECT_TRUE(SagaTests::Render::ColorNear(SagaTests::Render::PixelAt(on, 2u, 2u),
                                             SagaTests::Render::PixelAt(off, 2u, 2u),
                                             kTolerance));
}

TEST_F(DiligentAntiAliasingGPU, SwitchingOffAndBackOnDrawsTheSameFrame)
{
    const auto first = RenderWith(HighWithAa(Quality::AntiAliasingMode::Smaa));
    (void)RenderWith(HighWithAa(Quality::AntiAliasingMode::Off));
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().smaaPassExecuted, 0u);

    // Off gives the SMAA targets back; turning it on again rebuilds them.
    const auto again = RenderWith(HighWithAa(Quality::AntiAliasingMode::Smaa));
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().smaaPassExecuted, 1u);

    std::uint32_t differing = 0;
    for (std::uint32_t y = 0; y < kHeight; ++y)
    {
        for (std::uint32_t x = 0; x < kWidth; ++x)
        {
            if (!SagaTests::Render::ColorNear(SagaTests::Render::PixelAt(first, x, y),
                                              SagaTests::Render::PixelAt(again, x, y),
                                              1))
            {
                ++differing;
            }
        }
    }
    EXPECT_EQ(differing, 0u);
}

TEST_F(DiligentAntiAliasingGPU, WithoutToneMappingTheFrameIsLeftAsDrawn)
{
    // SMAA rides on the tone-map pass; a view that skips tone mapping draws
    // straight to the back buffer and keeps its hard edges.
    (void)RenderWith(HighWithAa(Quality::AntiAliasingMode::Smaa), ToneMapper::None);
    const auto diag = m_Backend.LastFrameDiagnostics();
    EXPECT_EQ(diag.smaaPassExecuted, 0u);
}
