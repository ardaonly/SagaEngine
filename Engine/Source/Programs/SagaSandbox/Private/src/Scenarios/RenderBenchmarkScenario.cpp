// SPDX-License-Identifier: MPL-2.0
/// @file RenderBenchmarkScenario.cpp
/// @brief Draws the render benchmark's stages one after another and writes
///        what each measured to a text file beside the working directory.
///
/// Run it as `SagaSandbox render_benchmark --no-vsync`, so frames are not
/// held to the display's rate.

#include "RenderBenchmark.h"

#include <SagaEngine/Core/Log/Log.h>
#include <SagaEngine/Platform/IWindow.h>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <imgui.h>
#include <string>

#include "SagaSandbox/Core/ScenarioRegistry.h"

namespace SagaSandbox
{
namespace
{
constexpr const char* kTag = "RenderBenchmark";

[[nodiscard]] const char* AdapterName(
    SagaEngine::Render::Quality::RenderAdapterClass adapter) noexcept
{
    using SagaEngine::Render::Quality::RenderAdapterClass;
    switch (adapter)
    {
    case RenderAdapterClass::Software:
        return "software";
    case RenderAdapterClass::Integrated:
        return "integrated GPU";
    case RenderAdapterClass::Discrete:
        return "discrete GPU";
    case RenderAdapterClass::Unknown:
        break;
    }
    return "unknown";
}

class RenderBenchmarkScenario final : public IScenario
{
public:
    static constexpr ScenarioDescriptor kDescriptor{
        "render_benchmark",
        "Render Benchmark",
        "Render",
        "Time the same scene of thousands of objects at several sizes and presets, and save a "
        "report."};

    const ScenarioDescriptor& GetDescriptor() const noexcept override { return kDescriptor; }

    void OnAttach(const ScenarioContext& ctx) override
    {
        m_backend = ctx.renderBackend;
        m_metrics = ctx.metrics;
        m_vsync = ctx.vsync;
    }

    bool OnInit() override
    {
        if (!m_backend)
        {
            LOG_ERROR(kTag, "No render backend; the benchmark needs one.");
            return false;
        }
        Start();
        return true;
    }

    void OnUpdate(float, uint64_t) override
    {
        const auto now = std::chrono::steady_clock::now();
        if (m_hasLast)
            m_run.Frame(std::chrono::duration<double>(now - m_last).count());
        m_last = now;
        m_hasLast = true;
        if (m_run.Finished() && m_reportPath.empty())
            Save();
    }

    void OnPrepareRender(SagaEngine::Render::Scene::Camera& camera,
                         SagaEngine::Render::Scene::RenderView& view,
                         float aspect) override
    {
        m_run.Prepare(camera, view, aspect);
    }

    void OnShutdown() override { m_run.Stop(); }

    void OnRenderDebugUI() override
    {
        ImGui::SetNextWindowSize({760, 420}, ImGuiCond_FirstUseEver);
        if (ImGui::Begin("Render Benchmark"))
        {
            if (!m_run.Error().empty())
                ImGui::TextColored({1.0f, 0.4f, 0.4f, 1.0f}, "%s", m_run.Error().c_str());
            if (m_vsync)
                ImGui::TextWrapped("Vsync is on, so frame times stop at the display's rate. "
                                   "Start with --no-vsync to measure.");
            ImGui::ProgressBar(m_run.Progress());
            if (m_run.Running())
                ImGui::Text("Stage %u of %zu", m_run.StageIndex() + 1u, m_run.StageCount());
            if (!m_reportPath.empty())
                ImGui::TextWrapped("Report saved to %s", m_reportPath.c_str());
            if (m_run.Finished() && ImGui::Button("Run again"))
                Start();
            ImGui::Separator();
            if (ImGui::BeginTable("results", 7, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg))
            {
                for (const char* name :
                     {"Objects", "Preset", "Median ms", "p95 ms", "p99 ms", "Worst ms", "GPU ms"})
                    ImGui::TableSetupColumn(name);
                ImGui::TableHeadersRow();
                static constexpr const char* kPresets[] = {"Low", "Medium", "High", "Ultra"};
                for (const auto& result : m_run.Results())
                {
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::Text("%u", result.stage.objects);
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(kPresets[static_cast<int>(result.stage.preset) & 3]);
                    for (const double ms : {result.cpu.medianMs,
                                            result.cpu.p95Ms,
                                            result.cpu.p99Ms,
                                            result.cpu.worstMs})
                    {
                        ImGui::TableNextColumn();
                        ImGui::Text("%.2f", ms);
                    }
                    ImGui::TableNextColumn();
                    if (result.gpuTimed)
                        ImGui::Text("%.2f", result.gpuFrameMs);
                    else
                        ImGui::TextDisabled("-");
                }
                ImGui::EndTable();
            }
        }
        ImGui::End();
    }

private:
    void Start()
    {
        m_reportPath.clear();
        m_hasLast = false;
        if (!m_run.Start(*m_backend, RenderBench::DefaultStages()))
            LOG_ERROR(kTag, "%s", m_run.Error().c_str());
    }

    void Save()
    {
        RenderBench::RunInfo info{};
        info.adapter = AdapterName(m_backend->QualityReport().adapter);
        if (m_metrics)
        {
            info.width = m_metrics->pixelWidth;
            info.height = m_metrics->pixelHeight;
        }
        info.vsync = m_vsync;
        const auto report = RenderBench::Report(info, m_run.Results());

        const std::time_t now = std::time(nullptr);
        std::tm local{};
#if defined(_WIN32)
        localtime_s(&local, &now);
#else
        localtime_r(&now, &local);
#endif
        char name[64];
        std::strftime(name, sizeof(name), "render-benchmark-%Y%m%d-%H%M%S.txt", &local);
        const auto path = std::filesystem::absolute(name);
        std::ofstream file(path, std::ios::binary);
        file << report;
        m_reportPath = file ? path.string()
                            : std::string("(could not write ") + path.string() + ")";
        LOG_INFO(kTag,
                 "Render benchmark finished; report: %s\n%s",
                 m_reportPath.c_str(),
                 report.c_str());
    }

    SagaEngine::Render::Backend::IRenderBackend* m_backend = nullptr;
    const Saga::WindowMetrics* m_metrics = nullptr;
    bool m_vsync = true;
    RenderBench::BenchmarkRun m_run;
    std::chrono::steady_clock::time_point m_last{};
    bool m_hasLast = false;
    std::string m_reportPath;
};
} // namespace

SAGA_SANDBOX_REGISTER_SCENARIO(RenderBenchmarkScenario);
} // namespace SagaSandbox
