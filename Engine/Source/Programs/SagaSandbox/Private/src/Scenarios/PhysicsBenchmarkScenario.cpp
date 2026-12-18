// SPDX-License-Identifier: MPL-2.0
#include "PhysicsBenchmark.h"
#include "SagaSandbox/Core/ScenarioRegistry.h"

#include <imgui.h>
#include <algorithm>

namespace SagaSandbox
{
namespace
{
void ResultRow(const char* label, const Bench::Result& result)
{
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::TextUnformatted(label);
    if (!result.complete)
    {
        ImGui::TableNextColumn();
        ImGui::TextDisabled("Pending");
        return;
    }
    ImGui::TableNextColumn();
    ImGui::Text("%.3f", result.medianMs);
    ImGui::TableNextColumn();
    ImGui::Text("%.3f", result.p95Ms);
    ImGui::TableNextColumn();
    ImGui::Text("%.3f", result.p99Ms);
    ImGui::TableNextColumn();
    ImGui::Text("%.3f", result.peakMs);
    ImGui::TableNextColumn();
    ImGui::Text("%d", result.active);
    ImGui::TableNextColumn();
    ImGui::Text("%.2f", result.lowestCentre);
}

class PhysicsBenchmarkScenario final : public IScenario
{
public:
    static constexpr ScenarioDescriptor kDescriptor{
        "physics_benchmark", "Physics Benchmark", "Physics",
        "Replay the same stacks or falling shapes in Saga and Jolt at 60 Hz."};

    const ScenarioDescriptor& GetDescriptor() const noexcept override { return kDescriptor; }
    bool OnInit() override
    {
        m_run.Start({});
        return true;
    }
    void OnUpdate(float, uint64_t) override { m_run.Tick(); }
    void OnShutdown() override { m_run.Stop(); }

    void OnRenderDebugUI() override
    {
        ImGui::SetNextWindowSize({740, 520}, ImGuiCond_FirstUseEver);
        if (ImGui::Begin("Physics Benchmark"))
        {
            ImGui::BeginDisabled(m_run.Running());
            ImGui::Combo("Dynamic bodies", &m_size, "100\0" "1000\0" "10000\0");
            ImGui::Combo("Layout", &m_layout, "Box towers\0Mixed drop\0");
            ImGui::SliderInt("Jolt workers", &m_workers, 0, 4);
            ImGui::SliderInt("Jolt collision steps", &m_intervals, 1, 16);
            ImGui::Checkbox("Allow sleep", &m_sleep);
            if (ImGui::Button("Run both"))
            {
                constexpr int counts[]{100, 1000, 10000};
                m_run.Start({counts[m_size], m_workers, m_layout == 1, m_sleep, m_intervals});
            }
            ImGui::EndDisabled();
            if (m_run.Running())
            {
                ImGui::SameLine();
                if (ImGui::Button("Cancel")) m_run.Stop();
            }
            ImGui::Separator();
            const auto& cfg = m_run.Config();
            ImGui::Text("%s  /  %d bodies  /  %d extra Jolt threads  /  sleep %s  /  %d collision steps",
                cfg.mixed ? "Mixed drop" : "Box towers", cfg.count, cfg.workers,
                cfg.sleep ? "on" : "off", cfg.collisionSteps);
            if (!m_run.Error().empty())
                ImGui::TextWrapped("%s", m_run.Error().c_str());
            else if (m_run.Running())
            {
                constexpr int warmup = Bench::Comparison::Warmup;
                constexpr int steps = warmup + Bench::Comparison::Samples;
                ImGui::Text("%s    %s   %d / %d", m_run.InJolt() ? "Jolt" : "Saga",
                    m_run.Steps() < warmup ? "Warmup" : "Measuring", m_run.Steps(), steps);
                ImGui::ProgressBar(float(m_run.Steps()) / steps, {-1, 6}, "");
            }
            else ImGui::TextUnformatted(m_run.Jolt().complete ? "Complete" : "Cancelled");

            if (ImGui::BeginTable("Step cost", 7, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV))
            {
                for (const char* name : {"Engine", "P50 ms", "P95 ms", "P99 ms", "Peak ms", "Awake", "Min Y (m)"})
                    ImGui::TableSetupColumn(name);
                ImGui::TableHeadersRow();
                ResultRow("Saga", m_run.Saga());
                ResultRow("Jolt", m_run.Jolt());
                ImGui::EndTable();
            }
            ImGui::TextDisabled("Fixed 60 Hz   /   30 warmup + 120 timed steps   /   setup and UI excluded");
            if (m_run.Saga().complete && m_run.Jolt().complete)
            {
                const double maxP95 = std::max({m_run.Saga().p95Ms, m_run.Jolt().p95Ms, 0.001});
                ImGui::TextUnformatted("Relative step time at P95  (shorter is faster)");
                ImGui::ProgressBar(float(m_run.Saga().p95Ms / maxP95), {-1, 18}, "Saga");
                ImGui::ProgressBar(float(m_run.Jolt().p95Ms / maxP95), {-1, 18}, "Jolt");
            }
            else if (m_run.Running() && m_run.Steps() > 0)
            {
                ImGui::PlotLines("Centre Y (m)", m_run.Heights().data(), int(m_run.Heights().size()),
                                 0, "First 40 bodies", -1.f, 11.f, {0, 84});
            }
        }
        ImGui::End();
    }

private:
    Bench::Comparison m_run;
    int m_size{}, m_layout{}, m_workers{}, m_intervals{1};
    bool m_sleep = true;
};
} // namespace

SAGA_SANDBOX_REGISTER_SCENARIO(PhysicsBenchmarkScenario);
} // namespace SagaSandbox
