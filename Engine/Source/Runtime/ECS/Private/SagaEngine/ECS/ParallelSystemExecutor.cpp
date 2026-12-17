// SPDX-License-Identifier: MPL-2.0
/// @file ParallelSystemExecutor.cpp
/// @brief Stable dependency ordering, access checks and simulation-thread command playback.

#include "SagaEngine/ECS/ParallelSystemExecutor.h"
#include "SagaEngine/Core/Profiling/ProfilerMacros.h"
#include "SagaEngine/Core/Log/Log.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <queue>
#include <span>
#include <utility>

namespace SagaEngine::ECS {

using Handle = ParallelSystemHandle;

Handle ParallelSystemExecutor::Register(Entry entry)
{
    if (running_ || entries_.size() >= Core::TaskGraph::kMaxNodes) return Handle::kInvalid;
    static std::atomic<uint64_t> next{1};
    entry.handle = static_cast<Handle>(next.fetch_add(1, std::memory_order_relaxed));
    entries_.push_back(std::move(entry));
    dirty_ = true;
    return entries_.back().handle;
}

Handle ParallelSystemExecutor::AddSystem(std::string name, ISystem* system)
{
    if (!system || running_) return Handle::kInvalid;
    const auto result = AddSerial(std::move(name), [system](double dt) {
        system->OnSystemUpdate(static_cast<float>(dt));
        return true;
    }, system->GetPriority());
    if (world_ && result != Handle::kInvalid) system->SetWorldState(world_);
    return result;
}

Handle ParallelSystemExecutor::AddSerial(std::string name, SerialStep step, int priority)
{
    if (!step) return Handle::kInvalid;
    return Register({{}, std::move(name), priority, std::move(step), {}, {}, {}});
}

Handle ParallelSystemExecutor::AddBuffered(
    std::string name, SystemAccess access, BufferedStep step, int priority)
{
    if (!world_ || !step) return Handle::kInvalid;
    return Register({{}, std::move(name), priority, {}, std::move(access), std::move(step), {}});
}

bool ParallelSystemExecutor::AddDependency(Handle predecessor, Handle successor)
{
    if (running_ || predecessor == successor) return false;
    const auto find = [&](Handle handle) {
        return std::find_if(entries_.begin(), entries_.end(),
            [handle](const Entry& entry) { return entry.handle == handle; });
    };
    const auto from = find(predecessor);
    const auto to = find(successor);
    if (from == entries_.end() || to == entries_.end()) return false;
    const auto index = static_cast<std::size_t>(to - entries_.begin());
    auto& edges = from->successors;
    if (std::find(edges.begin(), edges.end(), index) == edges.end())
    {
        edges.push_back(index);
        dirty_ = true;
    }
    return true;
}

bool ParallelSystemExecutor::BuildPlan()
{
    plan_.clear();
    std::vector<std::size_t> remaining(entries_.size());
    std::vector<std::size_t> earliest(entries_.size());
    for (const auto& entry : entries_)
        for (const auto to : entry.successors) ++remaining[to];

    using Key = std::pair<int, std::size_t>;
    std::priority_queue<Key, std::vector<Key>, std::greater<Key>> ready;
    for (std::size_t i = 0; i < entries_.size(); ++i)
        if (!remaining[i]) ready.emplace(entries_[i].priority, i);

    std::size_t count = 0;
    while (!ready.empty())
    {
        const auto [priority, i] = ready.top();
        ready.pop();
        const auto& entry = entries_[i];
        const auto conflicts = [&](std::size_t other) {
            const auto& peer = entries_[other];
            return peer.serial || peer.priority != priority || peer.access.ConflictsWith(entry.access);
        };
        if (entry.serial || earliest[i] >= plan_.size() ||
            std::any_of(plan_.back().begin(), plan_.back().end(), conflicts))
            plan_.emplace_back();
        plan_.back().push_back(i);
        ++count;
        for (const auto next : entry.successors)
        {
            earliest[next] = plan_.size();
            if (--remaining[next] == 0) ready.emplace(entries_[next].priority, next);
        }
    }
    if (count != entries_.size())
    {
        const auto blocked = std::find_if(remaining.begin(), remaining.end(), [](auto n) { return n != 0; });
        LOG_ERROR("ECS", "Dependency cycle blocks '%s'", entries_[blocked - remaining.begin()].name.c_str());
        plan_.clear();
        return false;
    }
    dirty_ = false;
    return true;
}

bool ParallelSystemExecutor::RunBatch(const Batch& batch, double dt)
{
    ++stats_.batches;
    const auto& first = entries_[batch.front()];
    if (first.serial)
    {
        SAGA_PROFILE_BLOCK("ECS.Systems.Serial");
        return first.serial(dt);
    }

    if (recordings_.size() < batch.size()) recordings_.resize(batch.size());
    auto results = std::span(recordings_).first(batch.size());
    // keep capacity between ticks but release captured values even on failure
    struct Cleanup
    {
        std::span<Recording> results;
        SystemCommandBuffer::Replacements& writes;
        ~Cleanup()
        {
            writes.clear();
            for (auto& result : results) result.commands.clear();
        }
    } cleanup{results, replacements_};

    const auto record = [&](std::size_t slot) {
        SAGA_PROFILE_BLOCK("ECS.Systems.Record");
        const auto& entry = entries_[batch[slot]];
        auto& result = results[slot];
        SystemCommandBuffer buffer(*world_, entry.access, result.commands);
        try
        {
            result.accepted = entry.buffered(buffer, dt);
        }
        catch (...)
        {
            // never let a system exception leave a worker with an unfinished job
            result.accepted = false;
        }
    };

    if (graph_ && batch.size() > 1)
    {
        if (graph_->NodeCount() != 0) return false;
        struct ClearGraph
        {
            Core::TaskGraph& graph;
            ~ClearGraph() { graph.Reset(); }
        } clear{*graph_};
        for (std::size_t i = 0; i < batch.size(); ++i)
        {
            const auto node = graph_->AddNode(entries_[batch[i]].name, [&, i] { record(i); });
            if (node == Core::TaskGraph::NodeHandle::kInvalid) return false;
        }
        ++stats_.workerBatches;
        if (!graph_->Execute()) return false;
    }
    else
    {
        for (std::size_t i = 0; i < batch.size(); ++i) record(i);
    }

    std::size_t pending = 0;
    for (std::size_t i = 0; i < results.size(); ++i)
    {
        if (!results[i].accepted)
        {
            LOG_ERROR("ECS", "System '%s' rejected its batch", entries_[batch[i]].name.c_str());
            return false;
        }
        pending += results[i].commands.size();
    }

    // jobs can finish in any order but the world shouldnt see that
    if (!pending) return true;
    SAGA_PROFILE_BLOCK("ECS.Systems.Publish");
    // one door changing shouldnt copy the whole zone
    // if any command needs a new slot keep the whole batch on the draft - arda
    const auto replay = [&](WorldState& target, SystemCommandBuffer::Replacements* writes) {
        for (const auto& result : results)
            for (const auto& command : result.commands)
                if (!command(target, writes)) return false;
        return true;
    };
    if (replay(*world_, &replacements_))
    {
        world_->PublishReplacements(replacements_);
        ++stats_.inPlaceBatches;
        stats_.publishedCommands += pending;
        return true;
    }
    const bool published = world_->TryUpdate([&](WorldState& draft) { return replay(draft, nullptr); });
    if (published) stats_.publishedCommands += pending;
    return published;
}

bool ParallelSystemExecutor::Execute(double dt)
{
    if (running_) return false;
    SAGA_PROFILE_BLOCK("ECS.Systems.Execute");
    stats_ = {};
    if (!std::isfinite(dt) || dt < 0) return false;
    if (dirty_ && !BuildPlan()) return false;
    struct RunGuard
    {
        bool& running;
        ~RunGuard() { running = false; }
    } guard{running_};
    running_ = true;
    for (const auto& batch : plan_)
        if (!RunBatch(batch, dt)) return false;
    return true;
}

void ParallelSystemExecutor::Reset()
{
    if (running_) return;
    entries_.clear();
    recordings_.clear();
    replacements_.clear();
    stats_ = {};
    plan_.clear();
    dirty_ = true;
}

} // namespace SagaEngine::ECS
