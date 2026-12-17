// SPDX-License-Identifier: MPL-2.0
/// @file ParallelSystemExecutor.h
/// @brief Deterministic ECS scheduling with optional parallel command recording.

#pragma once

#include "SagaEngine/Core/Threading/TaskGraph.h"
#include "SagaEngine/ECS/System.h"
#include "SagaEngine/ECS/SystemCommandBuffer.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace SagaEngine::ECS {

enum class ParallelSystemHandle : uint64_t { kInvalid = 0 };

struct SystemExecutionStats
{
    std::size_t batches{};
    std::size_t workerBatches{};
    std::size_t publishedCommands{};
    std::size_t inPlaceBatches{};
};

/// The caller owns system lifetimes and dispatches component events at a safe tick boundary.
/// Use a dedicated empty graph for parallel recording. Without it the same batches run inline.
class ParallelSystemExecutor final
{
public:
    using SerialStep = std::function<bool(double)>;
    using BufferedStep = std::function<bool(SystemCommandBuffer&, double)>;

    explicit ParallelSystemExecutor(Core::TaskGraph& graph) noexcept : graph_(&graph) {}
    explicit ParallelSystemExecutor(WorldState& world, Core::TaskGraph* graph = nullptr) noexcept
        : world_(&world), graph_(graph) {}
    ParallelSystemExecutor(const ParallelSystemExecutor&) = delete;
    ParallelSystemExecutor& operator=(const ParallelSystemExecutor&) = delete;

    /// Existing systems can mutate the world directly, so they run on the caller thread.
    [[nodiscard]] ParallelSystemHandle AddSystem(std::string name, ISystem* system);
    [[nodiscard]] ParallelSystemHandle AddSerial(std::string name, SerialStep step, int priority = 0);
    [[nodiscard]] ParallelSystemHandle AddBuffered(
        std::string name, SystemAccess access, BufferedStep step, int priority = 0);

    /// Dependencies take precedence over priority. Lower priority numbers run first, then registration order.
    bool AddDependency(ParallelSystemHandle predecessor, ParallelSystemHandle successor);
    /// Cycles fail before any update. A failed buffered batch discards all its commands.
    [[nodiscard]] bool Execute(double dt);
    void Reset();
    [[nodiscard]] SystemExecutionStats LastExecution() const noexcept { return stats_; }
    [[nodiscard]] std::size_t SystemCount() const noexcept { return entries_.size(); }

private:
    struct Entry
    {
        ParallelSystemHandle handle;
        std::string name;
        int priority;
        SerialStep serial;
        SystemAccess access;
        BufferedStep buffered;
        std::vector<std::size_t> successors;
    };
    using Batch = std::vector<std::size_t>;

    [[nodiscard]] bool BuildPlan();
    [[nodiscard]] bool RunBatch(const Batch& batch, double dt);
    [[nodiscard]] ParallelSystemHandle Register(Entry entry);

    WorldState* world_{};
    Core::TaskGraph* graph_{};
    std::vector<Entry> entries_;
    std::vector<Batch> plan_;
    struct Recording
    {
        std::vector<SystemCommandBuffer::Command> commands;
        bool accepted{};
    };
    std::vector<Recording> recordings_;
    SystemCommandBuffer::Replacements replacements_;
    SystemExecutionStats stats_;
    bool dirty_{true};
    bool running_{false};
};

} // namespace SagaEngine::ECS
