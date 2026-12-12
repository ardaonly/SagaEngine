// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Input/Mapping/InputAction.h"

#include <cstddef>
#include <optional>
#include <string_view>
#include <vector>

namespace SagaEngine::Input
{
enum class InteractionType { Tap, Hold, DoubleTap, Chord, Combo };

std::optional<InteractionType> ParseInteractionType(std::string_view name);
bool ValidInteraction(InteractionType type, size_t count, uint32_t durationMs, uint32_t windowMs);

// Inputs are resolved button IDs. Outputs are distinct, non-recursive actions.
// Tap is shorter than durationMs. Hold starts at that exact boundary.
// DoubleTap measures release to press. Combo measures consecutive press gaps.
struct InputInteraction
{
    InputActionId output;
    InteractionType type;
    std::vector<InputActionId> inputs;
    uint32_t durationMs = 0;
    uint32_t windowMs = 0;
};

class InputInteractions
{
public:
    bool Bind(InputInteraction binding);
    [[nodiscard]] bool Empty() const noexcept { return rules_.empty(); }
    [[nodiscard]] bool IsOutput(InputActionId id) const;
    void AdvanceTime(uint64_t timestampUs, uint32_t tick, std::vector<InputActionEvent>& events);
    void Edge(InputActionId id, bool down, bool cancelled, uint32_t tick,
              std::vector<InputActionEvent>& events);
    void Finish(size_t first, uint32_t tick, std::vector<InputActionEvent>& events) const;
    void BreakSequences();
    void Cancel(uint32_t tick, std::vector<InputActionEvent>& events);

private:
    struct State
    {
        uint64_t started = 0;
        uint64_t last = 0;
        uint32_t mask = 0;
        size_t matched = 0;
        bool down = false;
        bool active = false;
    };
    struct Rule
    {
        InputInteraction binding;
        State state;
        std::vector<size_t> prefix;
    };
    uint64_t now_ = 0;
    std::vector<Rule> rules_;
    std::vector<size_t> pendingHolds_;
};
} // namespace SagaEngine::Input
