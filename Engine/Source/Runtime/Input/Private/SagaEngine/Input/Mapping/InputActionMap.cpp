// SPDX-License-Identifier: MPL-2.0
/// @file InputActionMap.cpp
/// @brief Resolves physical input chords into gameplay action events.

#include "SagaEngine/Input/Mapping/InputActionMap.h"

#include <algorithm>
#include <cmath>
#include <string_view>
#include <type_traits>
#include <tuple>
#include <utility>
#include <variant>

namespace SagaEngine::Input
{
namespace
{
    bool Overlaps(const GamepadAnalogChord& a, const GamepadAnalogChord& b) noexcept
    {
        return a.x == b.x || a.x == b.y ||
               (a.y != GamepadAxis::Unknown && (a.y == b.x || a.y == b.y));
    }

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
                else if constexpr (std::is_same_v<A, GamepadButtonChord> || std::is_same_v<A, TouchButtonChord>)
                {
                    return a.button == b.button;
                }
                else if constexpr (std::is_same_v<A, TouchAxisChord> || std::is_same_v<A, MouseAxisChord>)
                    return a.axis == b.axis;
                else if constexpr (std::is_same_v<A, GamepadAnalogChord>)
                {
                    return a.x == b.x && a.y == b.y;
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

bool AxisProcessor::Valid() const noexcept
{
    return deadZone >= 0.f && deadZone < saturation && saturation <= 1.f &&
           exponent >= 0.1f && exponent <= 8.f;
}

AxisValue AxisProcessor::Apply(float x, float y) const noexcept
{
    if (!Valid() || !std::isfinite(x) || !std::isfinite(y)) return {};
    x = std::clamp(x, -1.f, 1.f);
    y = std::clamp(y, -1.f, 1.f);
    const float length = std::sqrt(x * x + y * y);
    if (length <= deadZone) return {};
    const float t = std::min((length - deadZone) / (saturation - deadZone), 1.f);
    const float scale = (exponent == 1.f ? t : std::pow(t, exponent)) / length;
    return {(invertX ? -x : x) * scale, (invertY ? -y : y) * scale};
}

InputActionMap::InputActionMap(std::string name)
    : m_name(std::move(name))
{
}

void InputActionMap::Bind(InputActionId action, InputChord chord, bool consumeInput)
{
    m_bindings.push_back(InputBinding{ action, std::move(chord), consumeInput });
}

bool InputActionMap::BindExclusive(InputActionId action, InputChord chord, bool consumeInput)
{
    if (std::any_of(m_bindings.begin(), m_bindings.end(),
        [&](const InputBinding& binding) {
            const auto* a = std::get_if<GamepadAnalogChord>(&binding.chord);
            const auto* b = std::get_if<GamepadAnalogChord>(&chord);
            return a && b ? Overlaps(*a, *b) : ChordsEqual(binding.chord, chord);
        }))
        return false;
    Bind(action, std::move(chord), consumeInput);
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

void InputActionMapStack::Sort()
{
    std::sort(m_stack.begin(), m_stack.end(), [](const Layer& a, const Layer& b)
    {
        return std::tie(a.priority, a.activation) < std::tie(b.priority, b.activation);
    });
}

void InputActionMapStack::Push(std::shared_ptr<InputActionMap> map, int priority, bool exclusive)
{
    if (!map) return;
    m_stack.push_back({std::move(map), priority, exclusive, ++m_revision});
    Sort();
}

bool InputActionMapStack::SetPriority(std::string_view name, int priority)
{
    const auto layer = std::find_if(m_stack.rbegin(), m_stack.rend(),
        [name](const Layer& item) { return item.map->GetName() == name; });
    if (layer == m_stack.rend()) return false;
    if (layer->priority != priority)
    {
        layer->priority = priority;
        ++m_revision;
        Sort();
    }
    return true;
}

bool InputActionMapStack::Contains(std::string_view name) const
{
    return std::any_of(m_stack.begin(), m_stack.end(),
        [name](const Layer& item) { return item.map->GetName() == name; });
}

bool InputActionMapStack::HasExclusiveLayer() const
{
    return std::any_of(m_stack.begin(), m_stack.end(),
        [](const Layer& item) { return item.exclusive; });
}

void InputActionMapStack::Pop()
{
    if (m_stack.empty()) return;
    m_stack.pop_back();
    ++m_revision;
}

void InputActionMapStack::Remove(std::string_view name)
{
    if (std::erase_if(m_stack, [name](const Layer& item) { return item.map->GetName() == name; }))
        ++m_revision;
}

void InputActionMapStack::Clear()
{
    if (!m_stack.empty()) ++m_revision;
    m_stack.clear();
}

} // namespace SagaEngine::Input
