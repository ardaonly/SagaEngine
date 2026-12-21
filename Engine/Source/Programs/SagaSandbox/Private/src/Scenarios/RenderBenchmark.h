// SPDX-License-Identifier: MPL-2.0
/// @file RenderBenchmark.h
/// @brief A fixed scene drawn at several sizes and quality presets, timed
///        frame by frame, so render changes can be compared on one machine.
///
/// Layer  : Sandbox / Scenarios
/// Purpose: The same thousands of boxes and spheres, lights and camera path
///          every run. Each stage warms up, then times its frames on the CPU
///          (the whole frame, present included) and reads the GPU's own
///          timings per pass. The report is plain text, one stage a line.

#pragma once

#include <SagaEngine/Math/Mat4.h>
#include <SagaEngine/Render/Backend/IRenderBackend.h>
#include <SagaEngine/Render/Materials/Material.h>
#include <SagaEngine/Render/Quality/RenderQualitySettings.h>
#include <SagaEngine/Render/Scene/Camera.h>
#include <SagaEngine/Render/Scene/RenderView.h>
#include <array>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace SagaSandbox::RenderBench
{

/// One timed run: how many objects, at which quality.
struct Stage
{
    std::uint32_t objects = 0;
    SagaEngine::Render::Quality::RenderQualityPreset preset =
        SagaEngine::Render::Quality::RenderQualityPreset::High;
};

/// 1,000, 4,000 and 16,000 objects at High, then 4,000 at Low, Medium and
/// Ultra.
[[nodiscard]] std::vector<Stage> DefaultStages();

/// Frame times of one stage, in milliseconds.
struct Stats
{
    std::uint32_t frames = 0;
    double averageMs = 0.0;
    double medianMs = 0.0;
    double p95Ms = 0.0;
    double p99Ms = 0.0;
    double worstMs = 0.0;
};

/// Nearest-rank percentiles of `samples`; all zero when there are none.
[[nodiscard]] Stats Summarize(std::vector<double> samples);

/// Where one object stands and which of the meshes and materials it uses.
struct ObjectPlacement
{
    SagaEngine::Math::Mat4 model;
    std::uint32_t mesh = 0;     ///< 0 box, 1 sphere
    std::uint32_t material = 0; ///< 0 to kMaterials - 1
};

inline constexpr std::uint32_t kMaterials = 8;
inline constexpr std::uint32_t kLocalLights = 64;
/// Metres between neighbouring objects.
inline constexpr float kSpacing = 3.0f;

/// `count` objects on a square grid around the origin, each turned and
/// sized by its index alone, so every run places them alike.
[[nodiscard]] std::vector<ObjectPlacement> Layout(std::uint32_t count);

/// Half the width of the square `count` objects cover.
[[nodiscard]] float HalfExtent(std::uint32_t count) noexcept;

/// The camera circling the grid of `count` objects, `frame` frames into a
/// stage: a full turn takes kTurnFrames.
inline constexpr std::uint32_t kTurnFrames = 600;
[[nodiscard]] SagaEngine::Render::Scene::Camera CameraAt(std::uint32_t count,
                                                         std::uint32_t frame,
                                                         float aspect);

/// The sun, the local lights and a hazy sky, the same for every stage.
void Light(SagaEngine::Render::Scene::RenderView& view, std::uint32_t count);

/// What one stage measured.
struct StageResult
{
    Stage stage;
    std::uint32_t drawItems = 0;
    Stats cpu;
    bool gpuTimed = false;
    double gpuFrameMs = 0.0;
    /// GPU milliseconds per frame for each pass, in the order they ran.
    std::vector<std::pair<std::string, double>> gpuPasses;
};

/// What the report says about where it ran.
struct RunInfo
{
    /// The adapter's kind as the backend sees it: software, integrated,
    /// discrete or unknown.
    std::string adapter;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    bool vsync = true;
};

/// The report: a header, then one line per stage and the GPU passes.
[[nodiscard]] std::string Report(const RunInfo& info, const std::vector<StageResult>& results);

/// Runs the stages one after another, a frame at a time, driven by the
/// sandbox: Frame() once per frame with the time since the last, then
/// Prepare() to fill the frame's view.
class BenchmarkRun
{
public:
    static constexpr std::uint32_t kWarmupFrames = 60;
    static constexpr std::uint32_t kMeasuredFrames = 240;

    /// Makes the meshes and materials and starts the first stage. False,
    /// with Error() set, when the backend cannot make them.
    bool Start(SagaEngine::Render::Backend::IRenderBackend& backend, std::vector<Stage> stages);
    /// Frees what Start made and sets the quality back to High.
    void Stop();

    /// One frame went by, `seconds` long.
    void Frame(double seconds);
    void Prepare(SagaEngine::Render::Scene::Camera& camera,
                 SagaEngine::Render::Scene::RenderView& view,
                 float aspect) const;

    [[nodiscard]] bool Running() const noexcept { return m_backend && m_stage < m_stages.size(); }
    [[nodiscard]] bool Finished() const noexcept { return m_backend && m_stage >= m_stages.size(); }
    /// From 0 to 1 over every stage.
    [[nodiscard]] float Progress() const noexcept;
    [[nodiscard]] const std::vector<StageResult>& Results() const noexcept { return m_results; }
    [[nodiscard]] const std::string& Error() const noexcept { return m_error; }
    [[nodiscard]] std::uint32_t StageIndex() const noexcept { return m_stage; }
    [[nodiscard]] std::size_t StageCount() const noexcept { return m_stages.size(); }

private:
    void BeginStage();
    void ReadGpu();
    void EndStage();

    SagaEngine::Render::Backend::IRenderBackend* m_backend = nullptr;
    std::vector<Stage> m_stages;
    std::uint32_t m_stage = 0;
    std::uint32_t m_frame = 0;
    std::vector<ObjectPlacement> m_layout;
    std::vector<double> m_samples;
    std::vector<StageResult> m_results;
    std::string m_error;

    std::array<SagaEngine::Render::World::MeshId, 3> m_meshes{};
    std::array<SagaEngine::Render::World::MaterialId, kMaterials + 1> m_materials{};
    SagaEngine::Render::TextureHandle m_white = SagaEngine::Render::TextureHandle::kInvalid;

    // GPU windows read while measuring, weighted by their frames.
    double m_gpuLastFrameMs = -1.0;
    std::uint32_t m_gpuLastFrames = 0;
    double m_gpuWeight = 0.0;
    double m_gpuFrameSum = 0.0;
    std::vector<std::pair<std::string, double>> m_gpuPassSums;
};

} // namespace SagaSandbox::RenderBench
