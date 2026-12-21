// SPDX-License-Identifier: MPL-2.0
#include <gtest/gtest.h>

#include <cmath>

#include "Scenarios/RenderBenchmark.h"

namespace SagaSandbox::RenderBench
{
using SagaEngine::Render::Quality::RenderQualityPreset;

TEST(RenderBenchmark, SummarizesWithNearestRankPercentiles)
{
    std::vector<double> samples;
    for (int i = 100; i >= 1; --i)
        samples.push_back(i);
    const Stats stats = Summarize(samples);
    EXPECT_EQ(stats.frames, 100u);
    EXPECT_DOUBLE_EQ(stats.averageMs, 50.5);
    EXPECT_DOUBLE_EQ(stats.medianMs, 50.0);
    EXPECT_DOUBLE_EQ(stats.p95Ms, 95.0);
    EXPECT_DOUBLE_EQ(stats.p99Ms, 99.0);
    EXPECT_DOUBLE_EQ(stats.worstMs, 100.0);

    const Stats none = Summarize({});
    EXPECT_EQ(none.frames, 0u);
    EXPECT_DOUBLE_EQ(none.worstMs, 0.0);
}

TEST(RenderBenchmark, PlacesTheSameObjectsEveryRun)
{
    const auto first = Layout(1000);
    const auto second = Layout(1000);
    ASSERT_EQ(first.size(), 1000u);
    ASSERT_EQ(second.size(), 1000u);
    bool boxes = false, spheres = false;
    for (std::size_t i = 0; i < first.size(); ++i)
    {
        EXPECT_EQ(first[i].mesh, second[i].mesh);
        EXPECT_EQ(first[i].material, second[i].material);
        EXPECT_LT(first[i].material, kMaterials);
        for (int c = 0; c < 16; ++c)
            EXPECT_EQ(first[i].model.data[c], second[i].model.data[c]);
        const float x = first[i].model.data[12], z = first[i].model.data[14];
        EXPECT_LE(std::abs(x), HalfExtent(1000) + kSpacing);
        EXPECT_LE(std::abs(z), HalfExtent(1000) + kSpacing);
        (first[i].mesh == 0 ? boxes : spheres) = true;
    }
    EXPECT_TRUE(boxes);
    EXPECT_TRUE(spheres);
    EXPECT_LT(HalfExtent(1000), HalfExtent(16000));
}

TEST(RenderBenchmark, DefaultStagesGrowThenChangeThePreset)
{
    const auto stages = DefaultStages();
    ASSERT_EQ(stages.size(), 6u);
    EXPECT_EQ(stages[0].objects, 1000u);
    EXPECT_EQ(stages[2].objects, 16000u);
    EXPECT_EQ(stages[3].preset, RenderQualityPreset::Low);
    EXPECT_EQ(stages[5].preset, RenderQualityPreset::Ultra);
}

TEST(RenderBenchmark, RunsEveryStageAndReportsEachOne)
{
    SagaEngine::Render::Backend::NullRenderBackend backend;
    BenchmarkRun run;
    ASSERT_TRUE(
        run.Start(backend, {{50, RenderQualityPreset::Low}, {200, RenderQualityPreset::Ultra}}))
        << run.Error();
    EXPECT_EQ(backend.QualityReport().requested.preset, RenderQualityPreset::Low);

    SagaEngine::Render::Scene::Camera camera;
    SagaEngine::Render::Scene::RenderView view;
    int frames = 0;
    while (run.Running() && frames < 10000)
    {
        view.Reset();
        run.Prepare(camera, view, 16.0f / 9.0f);
        if (run.StageIndex() == 1)
            EXPECT_GE(view.DrawCount(), 200u);
        run.Frame(0.004);
        ++frames;
    }
    ASSERT_TRUE(run.Finished());
    EXPECT_EQ(frames,
              2 * static_cast<int>(BenchmarkRun::kWarmupFrames + BenchmarkRun::kMeasuredFrames));
    ASSERT_EQ(run.Results().size(), 2u);
    for (const auto& result : run.Results())
    {
        EXPECT_EQ(result.cpu.frames, BenchmarkRun::kMeasuredFrames);
        EXPECT_NEAR(result.cpu.medianMs, 4.0, 1e-9);
        EXPECT_GT(result.drawItems, result.stage.objects);
        EXPECT_FALSE(result.gpuTimed);
    }
    EXPECT_FLOAT_EQ(run.Progress(), 1.0f);

    RunInfo info;
    info.adapter = "software";
    info.width = 1280;
    info.height = 720;
    info.vsync = false;
    const std::string report = Report(info, run.Results());
    EXPECT_NE(report.find("software, 1280x720, vsync off"), std::string::npos) << report;
    EXPECT_NE(report.find("Ultra"), std::string::npos) << report;
    EXPECT_NE(report.find("    200  "), std::string::npos) << report;

    run.Stop();
    EXPECT_EQ(backend.QualityReport().requested.preset, RenderQualityPreset::High);
    EXPECT_FALSE(run.Running());
}
} // namespace SagaSandbox::RenderBench
