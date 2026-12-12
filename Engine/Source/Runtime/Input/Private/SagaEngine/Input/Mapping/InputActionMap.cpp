// SPDX-License-Identifier: MPL-2.0
/// @file InputActionMap.cpp
/// @brief Resolves physical input chords into gameplay action events.

#include "SagaEngine/Input/Mapping/InputActionMap.h"

#include <algorithm>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>

namespace SagaEngine::Input
{
namespace
{
    /// Compare two input chords by value without requiring operator== in the header.
    [[nodiscard]] bool ChordsEqual(const InputChord& lhs, const InputChord& rhs) noexcept
    {
        return std::visit(
            [](const auto& a, const auto& b) -> bool
            {
                using A = std::decay_t<decltype(a)>;
                using B = std::decay_t<decltype(b)>;

                if constexpr (!std::is_same_v<A, B>)
                {
                    return false;
                }
                else if constexpr (std::is_same_v<A, KeyChord>)
                {
                    return a.key == b.key && a.modifiers == b.modifiers;
                }
                else if constexpr (std::is_same_v<A, MouseButtonChord>)
                {
                    return a.button == b.button && a.modifiers == b.modifiers;
                }
                else if constexpr (std::is_same_v<A, GamepadButtonChord>)
                {
                    return a.button == b.button;
                }
                else if constexpr (std::is_same_v<A, GamepadAxisChord>)
                {
                    return a.axis == b.axis
                        && a.threshold == b.threshold
                        && a.direction == b.direction;
                }
                else
                {
                    return false;
                }
            },
            lhs,
            rhs);
    }

} // namespace

// ─── Binding Management ──────────────────────────────────────────────────────

InputActionMap::InputActionMap(std::string name)
    : m_name(std::move(name))
{
}

void InputActionMap::Bind(InputActionId action, InputChord chord, bool consumeInput)
{
    m_bindings.push_back(InputBinding{ action, std::move(chord), consumeInput });
}

bool InputActionMap::BindExclusive(InputActionId action, InputChord chord)
{
    if (std::any_of(m_bindings.begin(), m_bindings.end(),
        [&](const InputBinding& binding) { return ChordsEqual(binding.chord, chord); }))
        return false;
    Bind(action, std::move(chord));
    return true;
}

void InputActionMap::Unbind(InputActionId action)
{
    std::erase_if(m_bindings,
        [action](const InputBinding& binding)
        {
            return binding.id == action;
        });
}

void InputActionMap::UnbindChord(InputActionId action, const InputChord& chord)
{
    std::erase_if(m_bindings,
        [&](const InputBinding& binding)
        {
            return binding.id == action && ChordsEqual(binding.chord, chord);
        });
}

void InputActionMap::Clear()
{
    m_bindings.clear();
}

bool InputActionMap::LoadFromConfig(std::string_view /*configText*/)
{
    // Project-level parsing is intentionally left to the game's data layer.
    return false;
}

// ─── Stack Resolution ────────────────────────────────────────────────────────

void InputActionMapStack::Push(std::shared_ptr<InputActionMap> map)
{
    m_stack.push_back(std::move(map));
}

void InputActionMapStack::Pop()
{
    if (!m_stack.empty())
    {
        m_stack.pop_back();
    }
}

void InputActionMapStack::Remove(std::string_view name)
{
    std::erase_if(m_stack,
        [name](const std::shared_ptr<InputActionMap>& map)
        {
            return map && map->GetName() == name;
        });
}

void InputActionMapStack::Clear()
{
    m_stack.clear();
}

} // namespace SagaEngine::Input
