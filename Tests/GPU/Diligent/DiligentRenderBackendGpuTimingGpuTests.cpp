// SPDX-License-Identifier: MPL-2.0
/// @file DiligentRenderBackendGpuTimingGpuTests.cpp
/// @brief GPU tests for per-pass GPU timings: which passes are timed and
///        that the numbers come back without the frame waiting for them.

#include "DiligentGpuTestFixture.h"

#include <algorithm>
#include <string>
#include <vector>

using namespace SagaEngine::Render::Backend;
using namespace SagaEngine::Render::Scene;
namespace EngineRender = SagaEngine::Render;

namespace
{

[[nodiscard]] std::vector<std::string> ScopeNames(
    const SagaEngine::Graphics::GraphicsGpuTimingReport& report)
{
    std::vector<std::string> names;
    for (const auto& scope : report.scopes)
        names.push_back(scope.name);
    return names;
}

} // namespace

class DiligentGpuTimingGPU : public DiligentGPU
{
protected:
    void SetUp() override
    {
        DiligentGPU::SetUp();
        if (!m_HasGPU)
            return;
        m_Mesh = m_Backend.CreateMesh(SagaTests::Render::BuildQuadMeshAsset(1.0f, 0.0f));
        m_Material = CreateSolidMaterial(601u,
                                         {200u, 200u, 200u, 255u},
                                         &m_Texture,
                                         EngineRender::OpaqueShadingModel::LitDiffuse);
    }

    void TearDown() override
    {
        if (m_HasGPU)
        {
            m_Backend.DestroyMaterial(m_Material);
            m_Backend.DestroyTexture(m_Texture);
            m_Backend.DestroyMesh(m_Mesh);
        }
        DiligentGPU::TearDown();
    }

    [[nodiscard]] RenderView MakeGameView(bool sky)
    {
        auto view = MakeSingleDrawView(m_Mesh, m_Material);
        view.lighting.directionalEnabled = true;
        view.lighting.shadowsEnabled = true;
        view.lighting.directional.direction = {0.2f, -0.3f, -1.0f};
        view.environment.post.toneMapper = ToneMapper::Aces;
        view.environment.sky.enabled = sky;
        return view;
    }

    /// Renders until a frame has come back from the GPU. Results trail by a
    /// few frames, so a handful is enough; more means something waits.
    [[nodiscard]] SagaEngine::Graphics::GraphicsGpuTimingReport RenderUntilMeasured(
        const RenderView& view)
    {
        auto report = m_Backend.BackendInterface().GpuPassTimings();
        for (int frame = 0; frame < 16 && report.sampledFrames == 0; ++frame)
        {
            m_Backend.BeginFrame();
            m_Backend.Submit(SagaTests::Render::MakeCamera(), view);
            m_Backend.EndFrame();
            report = m_Backend.BackendInterface().GpuPassTimings();
        }
        return report;
    }

    EngineRender::World::MeshId m_Mesh = EngineRender::World::MeshId::kInvalid;
    EngineRender::World::MaterialId m_Material = EngineRender::World::MaterialId::kInvalid;
    EngineRender::TextureHandle m_Texture = EngineRender::TextureHandle::kInvalid;
};

TEST_F(DiligentGpuTimingGPU, EveryPassOfAGameFrameIsTimedInOrder)
{
    if (!m_HasGPU)
        GTEST_SKIP() << "No GPU";
    const auto report = RenderUntilMeasured(MakeGameView(/*sky=*/true));
    if (!report.supported)
        GTEST_SKIP() << "The device cannot write GPU timestamps";

    ASSERT_GT(report.sampledFrames, 0u);
    EXPECT_GT(report.frameMilliseconds, 0.0);
    EXPECT_EQ(ScopeNames(report),
              (std::vector<std::string>{"Shadow",
                                        "DepthPrepass",
                                        "AmbientOcclusion",
                                        "ContactShadows",
                                        "Opaque",
                                        "Sky",
                                        "ScreenSpaceReflections",
                                        "Transparent",
                                        "ToneMap",
                                        "SmaaEdges",
                                        "SmaaWeights",
                                        "SmaaBlend"}));

    double passes = 0.0;
    for (const auto& scope : report.scopes)
    {
        EXPECT_GE(scope.milliseconds, 0.0) << scope.name;
        passes += scope.milliseconds;
    }
    // The passes run inside the frame, so together they cannot take longer.
    EXPECT_LE(passes, report.frameMilliseconds + 1e-6);
}

TEST_F(DiligentGpuTimingGPU, PassesThatDoNotRunAreNotListed)
{
    if (!m_HasGPU)
        GTEST_SKIP() << "No GPU";
    auto view = MakeGameView(/*sky=*/false);
    view.lighting.shadowsEnabled = false;
    view.environment.post.toneMapper = ToneMapper::None;
    const auto report = RenderUntilMeasured(view);
    if (!report.supported)
        GTEST_SKIP() << "The device cannot write GPU timestamps";

    ASSERT_GT(report.sampledFrames, 0u);
    EXPECT_EQ(ScopeNames(report), (std::vector<std::string>{"Opaque", "Transparent"}));
}

TEST_F(DiligentGpuTimingGPU, TimingsKeepComingWhileFramesKeepComing)
{
    if (!m_HasGPU)
        GTEST_SKIP() << "No GPU";
    const auto view = MakeGameView(/*sky=*/false);
    const auto first = RenderUntilMeasured(view);
    if (!first.supported)
        GTEST_SKIP() << "The device cannot write GPU timestamps";
    ASSERT_GT(first.sampledFrames, 0u);

    // Far more frames than the timer keeps in flight: none may be lost to
    // a stall, and the report stays well formed throughout.
    for (int frame = 0; frame < 40; ++frame)
    {
        m_Backend.BeginFrame();
        m_Backend.Submit(SagaTests::Render::MakeCamera(), view);
        m_Backend.EndFrame();
    }
    const auto later = m_Backend.BackendInterface().GpuPassTimings();
    EXPECT_TRUE(later.supported);
    EXPECT_GT(later.sampledFrames, 0u);
    EXPECT_EQ(ScopeNames(later),
              (std::vector<std::string>{"Shadow",
                                        "DepthPrepass",
                                        "AmbientOcclusion",
                                        "ContactShadows",
                                        "Opaque",
                                        "ScreenSpaceReflections",
                                        "Transparent",
                                        "ToneMap",
                                        "SmaaEdges",
                                        "SmaaWeights",
                                        "SmaaBlend"}));
}
