// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeGameplaySession.h
/// @brief Fixed-step simulation scheduling for runtime sessions.

#pragma once

#include "RuntimeScriptSession.h"
#include "RuntimeTriggerSession.h"

#include <SagaEngine/ECS/ParallelSystemExecutor.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <set>
#include <string>
#include <utility>

namespace SagaRuntimeApp
{

class RuntimePhysicsSession;
class RuntimeZoneInput;

struct RuntimeGameplayOwnershipCounters
{
    std::size_t runtimeEntities = 0;
    std::size_t scriptInstances = 0;
    std::size_t triggerBindings = 0;
    std::size_t activeTriggerOverlaps = 0;
    std::size_t stateKeys = 0;
    std::size_t pendingCollectibleRespawns = 0;

    bool operator==(const RuntimeGameplayOwnershipCounters&) const = default;
};

/// Single simulation-thread owner shared by graphical and headless adapters.
class RuntimeGameplaySession final
{
public:
    static constexpr std::uint32_t TickRate = 60;
    using FixedUpdate = std::function<bool(double)>;
    using LiveOwnershipQuery =
        std::function<RuntimeGameplayOwnershipCounters()>;

    RuntimeGameplaySession(RuntimeWorld& world, RuntimeScriptInputPort& input,
        RuntimeTriggerSession& triggers, FixedUpdate update,
        LiveOwnershipQuery liveOwnershipQuery, RuntimePhysicsSession* physics = nullptr,
        RuntimeZoneInput* zone = nullptr);

    [[nodiscard]] bool Advance(double deltaSeconds,
        std::set<std::string> pressed = {},
        std::set<std::string> held = {},
        std::set<std::string> released = {});
    // Publish before action callbacks. The next fixed update sees the same edges.
    void SubmitInput(std::set<std::string> pressed, std::set<std::string> held,
                     std::set<std::string> released);
    // Advance the already submitted input by wall time, without sampling it again.
    [[nodiscard]] bool AdvanceElapsed(double deltaSeconds,
        const std::function<bool()>& stopAfterTick = {});
    // Headless runs and scripted evidence advance exactly one tick at a time.
    [[nodiscard]] bool AdvanceFrame();
    void Reset() noexcept;
    /// Called once after all systems have completed a fixed tick.
    void SetTickObserver(std::function<void()> observer) { tickObserver_ = std::move(observer); }
    [[nodiscard]] RuntimeGameplayOwnershipCounters
        LiveOwnershipCounters() const;
    [[nodiscard]] std::uint64_t TickCount() const noexcept { return tickCount_; }

private:
    std::function<void()> tickObserver_;
    static constexpr double FixedDelta = 1.0 / TickRate;
    static constexpr double MaximumCatchUp = 0.25;
    RuntimeScriptInputPort& input_;
    RuntimeZoneInput* zone_;
    RuntimeTriggerSession& triggers_;
    SagaEngine::ECS::ParallelSystemExecutor schedule_;
    LiveOwnershipQuery liveOwnershipQuery_;
    bool pendingInput_ = false;
    double accumulator_ = 0;
    std::uint64_t tickCount_ = 0;
};

} // namespace SagaRuntimeApp
