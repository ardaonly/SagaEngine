// SPDX-License-Identifier: MPL-2.0
#pragma once

/// @file InputActionMap.h
/// @brief Maps physical input state to gameplay action events.
///
/// Layer  : Input / Mapping
/// Purpose: Given an InputState (which keys/buttons/axes are active),
///          produces a list of InputActionEvents for this frame.
///
///          This is the single layer where "W pressed" becomes "MoveForward".
///          Below this layer: physical codes. Above this layer: action IDs only.
///
/// Design notes:
///   - Maps are named and swappable at runtime (menu map, gameplay map, etc.).
///   - Multiple chords can bind to the same action (keyboard + gamepad).
///   - Map priority: if multiple maps are active, higher priority wins for
///     consumed inputs.
///   - InputActionMap is completely stateless regarding InputState — it
///     only reads from the state passed to Resolve() each frame.
///   - InputActionMap has NO knowledge of:
///       * Network or serialization
///       * SDL or any backend
///       * Game simulation

#include "SagaEngine/Input/Mapping/InputAction.h"
#include "SagaEngine/Input/Core/InputState.h"
#include <string>
#include <string_view>
#include <vector>
#include <span>
#include <memory>

namespace SagaEngine::Input
{

class InputActionMap
{
public:
    explicit InputActionMap(std::string name);

    // Map identity

    [[nodiscard]] std::string_view GetName() const noexcept { return m_name; }

    // Binding management

    /// Add a binding. Multiple bindings per action are allowed.
    void Bind(InputActionId action, InputChord chord, bool consumeInput = true);

    // Strict project maps reject an identical chord even for a different action.
    [[nodiscard]] bool BindExclusive(InputActionId action, InputChord chord, bool consumeInput = true);

    /// Remove all bindings for an action.
    void Unbind(InputActionId action);

    /// Remove a specific chord binding.
    void UnbindChord(InputActionId action, const InputChord& chord);

    /// Remove all bindings.
    void Clear();

    // Serialization

    /// Load bindings from a simple key-value config format.
    /// Actual format TBD per project. Returns false on parse error.
    bool LoadFromConfig(std::string_view configText);

    // Resolution

    /// Given the current InputState, produce all active action events.
    /// Call once per frame after all devices have been updated.
    /// outEvents is appended to (not cleared) — caller may pre-populate.
    ///
    /// @param state        The current input state (keyboard + mouse + gamepad)
    /// @param tick         Simulation tick to stamp on each event
    /// @param outEvents    Output vector — events are appended
    void Resolve(
        const InputState& state,
        uint32_t          tick,
        std::vector<InputActionEvent>& outEvents
    ) const;

    [[nodiscard]] std::span<const InputBinding> Bindings() const noexcept { return m_bindings; }

    // Diagnostics

    [[nodiscard]] size_t GetBindingCount() const noexcept { return m_bindings.size(); }

private:
    std::string                    m_name;
    std::vector<InputBinding>      m_bindings;
};

// Stack of maps
/// Multiple maps can be active simultaneously (e.g. vehicle + global bindings).
/// Consumed inputs in higher-priority maps block lower maps.

class InputActionMapStack
{
public:
    struct Layer
    {
        std::shared_ptr<InputActionMap> map;
        int priority;
        bool exclusive;
        uint64_t activation;
    };

    // Higher priorities win. Equal priorities use most recent activation.
    void Push(std::shared_ptr<InputActionMap> map, int priority = 0, bool exclusive = false);
    bool SetPriority(std::string_view name, int priority);
    [[nodiscard]] bool Contains(std::string_view name) const;
    [[nodiscard]] bool HasExclusiveLayer() const;

    /// Pop the top map.
    void Pop();

    /// Remove a specific map by name.
    void Remove(std::string_view name);

    /// Resolve all active maps in priority order.
    [[nodiscard]] std::vector<InputActionEvent> ResolveAll(
        const InputState& state,
        uint32_t          tick
    ) const;

    void Clear();

private:
    friend class InputActionResolver;
    friend class InputActionSet;
    bool m_muted = false;
    void Sort();
    std::vector<Layer> m_stack;
    uint64_t m_revision = 0;
};

} // namespace SagaEngine::Input
