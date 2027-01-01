// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeGameplaySession.cpp
/// @brief Fixed tick ordering and input accumulation.

#include "RuntimeGameplaySession.h"
#include "RuntimePhysicsSession.h"
#include "RuntimePlayWarnings.h"
#include "RuntimeZoneInput.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace SagaRuntimeApp
{

RuntimeGameplaySession::RuntimeGameplaySession(RuntimeWorld& world, RuntimeScriptInputPort& input,
    RuntimeTriggerSession& triggers, FixedUpdate update, LiveOwnershipQuery liveOwnershipQuery,
    RuntimePhysicsSession* physics, RuntimeZoneInput* zone)
    : input_(input), zone_(zone), triggers_(triggers), schedule_(world.Script().State()),
      liveOwnershipQuery_(std::move(liveOwnershipQuery))
{
    auto previous = schedule_.AddSerial("Scripts", std::move(update));
    const auto after = [&](const char* name, FixedUpdate step) {
        const auto next = schedule_.AddSerial(name, std::move(step));
        if (!schedule_.AddDependency(previous, next))
            throw std::logic_error("Invalid runtime system dependency");
        previous = next;
    };
    if (physics)
        after("Physics", [physics](double dt) {
            physics->Tick(dt);
            return true;
        });
    after("ComponentEvents", [&world](double) {
        world.Script().State().DispatchComponentEvents();
        return true;
    });
    // A touch whose behavior method is gone does nothing; it does not end
    // the game.
    after("Triggers", [&triggers](double) {
        for (const auto& problem : triggers.Tick())
            WarnPlay("scene", problem.code, "A touch in the scene calls " + problem.subject +
                ", which its behavior does not have, so it does nothing.", problem.subject);
        return true;
    });
}

bool RuntimeGameplaySession::Advance(
    const double deltaSeconds, std::set<std::string> pressed,
    std::set<std::string> held, std::set<std::string> released)
{
    if (!std::isfinite(deltaSeconds) || deltaSeconds < 0) return false;
    SubmitInput(std::move(pressed), std::move(held), std::move(released));
    return AdvanceElapsed(deltaSeconds);
}

void RuntimeGameplaySession::SubmitInput(std::set<std::string> pressed,
    std::set<std::string> held, std::set<std::string> released)
{
    if (pendingInput_)
        input_.Accumulate(std::move(pressed), std::move(held), std::move(released));
    else
        input_.Advance(std::move(pressed), std::move(held), std::move(released));
    pendingInput_ = true;
}

bool RuntimeGameplaySession::AdvanceElapsed(const double deltaSeconds,
    const std::function<bool()>& stopAfterTick)
{
    if (!std::isfinite(deltaSeconds) || deltaSeconds < 0) return false;
    // Poll at the ordinary rate even at zero speed. Only whole 1/60 game
    // seconds reach simulation, so slow motion never changes the physics step.
    accumulator_ += std::min(deltaSeconds, MaximumCatchUp);
    while (accumulator_ + 1e-12 >= FixedDelta)
    {
        accumulator_ -= FixedDelta;
        const bool paused = clock_ && clock_->Speed() == 0.0;
        gameSeconds_ += clock_ ? clock_->Advance(FixedDelta) : FixedDelta;
        if (paused)
        {
            if (!pendingInput_) input_.ClearEdges();
            if (pausedUpdate_ && !pausedUpdate_()) return false;
            pendingInput_ = false;
            input_.ClearEdges();
            input_.ConsumePointerInput();
        }

        if (gameSeconds_ + 1e-12 < FixedDelta)
        {
            if (!paused && idle_) idle_();
            if (stopAfterTick && stopAfterTick())
            {
                gameSeconds_ = accumulator_ = 0;
                return true;
            }
            continue;
        }
        while (gameSeconds_ + 1e-12 >= FixedDelta)
        {
            gameSeconds_ -= FixedDelta;
            if (!Step()) return false;
            if (stopAfterTick && stopAfterTick())
            {
                gameSeconds_ = accumulator_ = 0;
                return true;
            }
            if (clock_ && clock_->Speed() == 0.0)
            {
                gameSeconds_ = 0;
                break;
            }
        }
    }
    return true;
}

bool RuntimeGameplaySession::Step()
{
    if (!pendingInput_) input_.ClearEdges();
    pendingInput_ = false;
    if (!schedule_.Execute(FixedDelta)) return false;
    input_.ConsumePointerInput();
    ++tickCount_;
    if (tickObserver_) tickObserver_();
    if (zone_) return zone_->Step(TickRate);
    input_.StepNetworkInput(TickRate);
    return true;
}

void RuntimeGameplaySession::Reset() noexcept
{
    gameSeconds_ = 0;
    accumulator_ = 0;
    pendingInput_ = false;
    input_.Clear();
    triggers_.Reset();
}

RuntimeGameplayOwnershipCounters
RuntimeGameplaySession::LiveOwnershipCounters() const
{
    auto counters = liveOwnershipQuery_();
    counters.activeTriggerOverlaps = triggers_.OverlapCount();
    return counters;
}

bool RuntimeGameplaySession::AdvanceFrame()
{
    return AdvanceElapsed(FixedDelta);
}

} // namespace SagaRuntimeApp
