// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Input/Mapping/InputInteractions.h"
#include "SagaEngine/Input/Diagnostics/InputDebugger.h"

#include <algorithm>
#include <utility>

namespace SagaEngine::Input
{
std::optional<InteractionType> ParseInteractionType(std::string_view name)
{
    if (name == "Tap") return InteractionType::Tap;
    if (name == "Hold") return InteractionType::Hold;
    if (name == "DoubleTap") return InteractionType::DoubleTap;
    if (name == "Chord") return InteractionType::Chord;
    if (name == "Combo") return InteractionType::Combo;
    return {};
}

bool ValidInteraction(InteractionType type, size_t count, uint32_t durationMs, uint32_t windowMs)
{
    if (durationMs > 60000 || windowMs > 60000) return false;
    switch (type)
    {
    case InteractionType::Tap:
    case InteractionType::Hold:
        return count == 1 && durationMs && !windowMs;
    case InteractionType::DoubleTap:
        return count == 1 && durationMs && windowMs;
    case InteractionType::Chord:
        return count >= 2 && count <= 16 && !durationMs && !windowMs;
    case InteractionType::Combo:
        return count >= 2 && count <= 16 && !durationMs && windowMs;
    }
    return false;
}

bool InputInteractions::IsOutput(InputActionId id) const
{
    return std::any_of(rules_.begin(), rules_.end(),
        [id](const auto& rule) { return rule.binding.output == id; });
}

bool InputInteractions::Bind(InputInteraction binding)
{
    const auto& inputs = binding.inputs;
    if (!binding.output || IsOutput(binding.output) ||
        !ValidInteraction(binding.type, inputs.size(), binding.durationMs, binding.windowMs)) return false;
    for (const auto& rule : rules_)
        if (std::find(rule.binding.inputs.begin(), rule.binding.inputs.end(), binding.output)
            != rule.binding.inputs.end()) return false;
    for (auto it = inputs.begin(); it != inputs.end(); ++it)
    {
        if (!*it || *it == binding.output || IsOutput(*it)) return false;
        if (binding.type == InteractionType::Chord &&
            std::find(inputs.begin(), it, *it) != it) return false;
    }

    // Retain the longest usable prefix after a mismatch or a completed combo.
    std::vector<size_t> prefix;
    if (binding.type == InteractionType::Combo)
    {
        prefix.resize(inputs.size());
        for (size_t i = 1, j = 0; i < inputs.size(); ++i)
        {
            while (j && inputs[i] != inputs[j]) j = prefix[j - 1];
            if (inputs[i] == inputs[j]) ++j;
            prefix[i] = j;
        }
    }
    rules_.push_back({std::move(binding), {}, std::move(prefix)});
    return true;
}

void InputInteractions::AdvanceTime(uint64_t timestampUs, uint32_t tick,
                                    std::vector<InputActionEvent>& events)
{
    now_ = std::max(now_, timestampUs);
    // Fire overdue holds in deadline order even if a slow poll spans several.
    size_t due = 0;
    for (auto index : pendingHolds_)
    {
        auto& rule = rules_[index];
        if (now_ - rule.state.started < rule.binding.durationMs * 1000ULL) break;
        rule.state.active = true;
        if (auto* trace = InputTraceScope::Current())
            trace->Interaction(rule.binding.output, TraceReason::Performed,
                static_cast<float>(now_ - rule.state.started) / 1000.f, static_cast<float>(rule.binding.durationMs));
        events.push_back({rule.binding.output, ActionState::Pressed, 1.f, tick});
        ++due;
    }
    if (due) pendingHolds_.erase(pendingHolds_.begin(), pendingHolds_.begin() + due);
}

void InputInteractions::Edge(InputActionId id, bool down, bool cancelled, uint32_t tick,
                             std::vector<InputActionEvent>& events)
{
    for (size_t index = 0; index < rules_.size(); ++index)
    {
        auto& rule = rules_[index];
        const auto& binding = rule.binding;
        const auto& inputs = binding.inputs;
        const auto it = std::find(inputs.begin(), inputs.end(), id);
        if (it == inputs.end()) continue;
        auto& state = rule.state;
        const auto duration = binding.durationMs * 1000ULL;
        const auto window = binding.windowMs * 1000ULL;
        const auto report = [&](TraceReason reason) {
            if (auto* trace = InputTraceScope::Current())
                trace->Interaction(binding.output, reason, static_cast<float>(now_ - state.started) / 1000.f,
                                   static_cast<float>(binding.durationMs));
        };
        const auto setActive = [&](bool active) {
            if (state.active == active) return;
            state.active = active;
            if (active) report(TraceReason::Performed);
            events.push_back({binding.output, active ? ActionState::Pressed : ActionState::Released,
                              active ? 1.f : 0.f, tick, 0.f, !active && cancelled});
        };
        const auto pulse = [&] { setActive(true); setActive(false); };
        if (binding.type == InteractionType::Chord)
        {
            const auto bit = 1u << (it - inputs.begin());
            if (down && !state.mask) state.started = now_;
            if (down) state.mask |= bit;
            else state.mask &= ~bit;
            setActive(state.mask == (1u << inputs.size()) - 1);
            if (down && !state.active) report(TraceReason::Waiting);
            continue;
        }
        if (binding.type == InteractionType::Combo)
        {
            if (!down) continue;
            if (now_ - state.last > window)
            {
                if (state.matched) report(TraceReason::Expired);
                state.matched = 0;
            }
            if (!state.matched) state.started = now_;
            while (state.matched && inputs[state.matched] != id)
                state.matched = rule.prefix[state.matched - 1];
            if (inputs[state.matched] == id) ++state.matched;
            state.last = now_;
            if (state.matched == inputs.size())
            {
                pulse();
                state.matched = rule.prefix.back();
            }
            else if (state.matched) report(TraceReason::Waiting);
            continue;
        }
        if (state.down == down) continue;
        state.down = down;
        if (down)
        {
            if (state.matched && now_ - state.last > window) report(TraceReason::Expired);
            state.started = now_;
            report(TraceReason::Waiting);
            if (now_ - state.last > window) state.matched = 0;
            if (binding.type == InteractionType::Hold)
            {
                // Compare remaining durations to avoid overflowing the clock.
                const auto position = std::find_if(pendingHolds_.begin(), pendingHolds_.end(),
                    [&](size_t i) {
                        const auto& pending = rules_[i];
                        return pending.binding.durationMs * 1000ULL - (now_ - pending.state.started) > duration;
                    });
                pendingHolds_.insert(position, index);
            }
        }
        else if (binding.type == InteractionType::Hold)
        {
            if (!state.active) report(TraceReason::Cancelled);
            std::erase(pendingHolds_, index);
            setActive(false);
        }
        else if (cancelled || now_ - state.started >= duration)
        {
            report(cancelled ? TraceReason::Cancelled : TraceReason::Expired);
            state.matched = 0;
        }
        else if (binding.type == InteractionType::Tap || state.matched)
        {
            state.matched = 0;
            pulse();
        }
        else
        {
            state.matched = 1;
            state.last = now_;
        }
    }
}

void InputInteractions::Finish(size_t first, uint32_t tick, std::vector<InputActionEvent>& events) const
{
    for (const auto& rule : rules_)
    {
        if (!rule.state.active) continue;
        const auto id = rule.binding.output;
        if (std::none_of(events.begin() + first, events.end(), [id](const auto& event) {
                return event.id == id && event.state == ActionState::Pressed;
            }))
            events.push_back({id, ActionState::Held, 1.f, tick});
    }
}

void InputInteractions::BreakSequences()
{
    for (auto& rule : rules_) rule.state.matched = 0;
}

void InputInteractions::Cancel(uint32_t tick, std::vector<InputActionEvent>& events)
{
    for (auto& rule : rules_)
    {
        if (rule.state.active)
            events.push_back({rule.binding.output, ActionState::Released, 0.f, tick, 0.f, true});
        rule.state = {};
    }
    pendingHolds_.clear();
    now_ = 0;
}
} // namespace SagaEngine::Input
