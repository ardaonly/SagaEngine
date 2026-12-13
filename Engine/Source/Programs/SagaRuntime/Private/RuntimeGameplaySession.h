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
    [[nodiscard]] bool AdvanceFrame();
    void Reset() noexcept;
    [[nodiscard]] RuntimeGameplayOwnershipCounters
        LiveOwnershipCounters() const;
    [[nodiscard]] std::uint64_t TickCount() const noexcept { return tickCount_; }

private:
    static constexpr double FixedDelta = 1.0 / 60.0;
    static constexpr double MaximumCatchUp = 0.25;
    RuntimeScriptInputPort& input_;
    RuntimeZoneInput* zone_;
    RuntimeTriggerSession& triggers_;
    SagaEngine::ECS::ParallelSystemExecutor schedule_;
    LiveOwnershipQuery liveOwnershipQuery_;
    [[nodiscard]] bool RunTicks(double deltaSeconds);
    bool pendingInput_ = false;
    double accumulator_ = 0;
    std::uint64_t tickCount_ = 0;
};

} // namespace SagaRuntimeApp
