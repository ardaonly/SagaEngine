// SPDX-License-Identifier: MPL-2.0
#include "RuntimeGameplaySession.h"

#include <algorithm>
#include <cmath>

namespace SagaRuntimeApp
{

bool RuntimeGameplaySession::Advance(
    const double deltaSeconds, std::set<std::string> pressed,
    std::set<std::string> held, std::set<std::string> released)
{
    if (!std::isfinite(deltaSeconds) || deltaSeconds < 0) return false;
    SubmitInput(std::move(pressed), std::move(held), std::move(released));
    return RunTicks(deltaSeconds);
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

bool RuntimeGameplaySession::RunTicks(const double deltaSeconds)
{
    accumulator_ += std::min(deltaSeconds, MaximumCatchUp);
    while (accumulator_ + 1e-12 >= FixedDelta)
    {
        if (!pendingInput_) input_.ClearEdges();
        pendingInput_ = false;
        if (!update_(FixedDelta)) return false;
        if (!triggers_.Tick().empty()) return false;
        accumulator_ -= FixedDelta;
        ++tickCount_;
        input_.StepNetworkInput(static_cast<std::uint32_t>(1.0 / FixedDelta + 0.5));
    }
    return true;
}

void RuntimeGameplaySession::Reset() noexcept
{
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
    return RunTicks(FixedDelta);
}

} // namespace SagaRuntimeApp
