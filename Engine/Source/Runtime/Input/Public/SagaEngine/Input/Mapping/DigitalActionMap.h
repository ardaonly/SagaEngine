// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Input/Mapping/InputActionResolver.h"

#include <cstddef>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace SagaEngine::Input
{
// Names serialized in project input maps. Physical controller instance ids are
// deliberately absent from bindings and are resolved when events arrive.
std::optional<DigitalControl> ParseDigitalControl(std::string_view device, std::string_view control);

// Friendly key names for scripts. Project binding tokens stay strict.
struct KeyboardKeys
{
    KeyCode first;
    KeyCode second = KeyCode::Unknown; // Either side of Shift, Ctrl or Alt.
};
[[nodiscard]] std::optional<KeyboardKeys> ParseKeyboardKeys(std::string_view name);

// First supported press in event order. Escape cancels on every device.
std::optional<std::string> CaptureDigitalControl(const RawInputFrame& raw, std::string_view device);

enum class ActionValueType { Button, Axis1D, Axis2D };
enum class AxisDirection { Analog, NegativeX, PositiveX, NegativeY, PositiveY };

struct AxisBinding
{
    InputChord chord;
    AxisDirection direction;
};

// The cooker and the runtime use the same physical control vocabulary.
std::optional<AxisBinding> ParseAxisBinding(ActionValueType type, std::string_view device,
    std::string_view control, std::string_view direction, AxisProcessor processor = {});

class InputActionSet
{
public:
    InputActionSet();
    [[nodiscard]] bool ConfigureTouch(TouchSettings settings) noexcept { return resolver_.ConfigureTouch(settings); }
    [[nodiscard]] const TouchGestures& Touch() const noexcept { return resolver_.Touch(); }
    // A stream owns its mutable bindings and activation history.
    InputActionSet(const InputActionSet&) = delete;
    InputActionSet& operator=(const InputActionSet&) = delete;
    InputActionSet(InputActionSet&&) = default;
    InputActionSet& operator=(InputActionSet&&) = default;
    bool DefineContext(std::string name, int priority, bool exclusive = false, bool enabled = false);
    bool PushContext(std::string_view name);
    bool PopContext(std::string_view name);
    bool IsContextActive(std::string_view name) const;
    bool SetContextPriority(std::string_view name, int priority);
    bool Bind(std::string action, DigitalControl control, std::string_view context = {},
              bool consumeInput = true);
    // Register after the authored controls. Observations share their layer's
    // routing but never consume a chord or appear as dispatchable actions.
    bool ObserveKey(std::string name, KeyboardKeys keysToWatch, const std::set<std::string>& contexts);
    void AppendObservedKeys(std::set<std::string>& pressed, std::set<std::string>& held,
                            std::set<std::string>& released) const;
    bool IsObservedKey(std::string_view name) const { return observedNames_.contains(name); }
    bool BindInteraction(std::string action, InteractionType type, const std::vector<std::string>& inputs,
                         uint32_t durationMs = 0, uint32_t windowMs = 0);
    bool BindAxis(std::string action, ActionValueType type, AxisBinding binding,
                  std::string_view context = {}, bool consumeInput = true);
    [[nodiscard]] std::optional<ActionValueType> ValueType(std::string_view name) const;
    [[nodiscard]] std::optional<AxisValue> Axis(std::string_view name) const;
    [[nodiscard]] std::string_view ActionName(InputActionId id) const noexcept
    {
        if (!id || id > sources_.size()) return {};
        return sources_[id - 1].name;
    }
    // Keep the resolver, activation order and current dispatch snapshot intact.
    bool CompatibleControls(const InputActionSet& candidate) const;
    bool ReplaceControls(InputActionSet&& candidate);
    void Advance(const RawInputFrame& raw, bool muted = false);
    // Optional fixed-step sampling after ordinary per-frame consumers have read Axis().
    void AccumulatePointerDeltas();
    void ClearPointerDeltas() noexcept;
    void Cancel();
    // Append a synthetic tap without releasing a physical source already held.
    void Tap(DigitalControl control);
    // Append one logical button pulse after Advance. Respect active contexts without
    // replaying a physical key that may also be bound to another action.
    bool TriggerButton(const std::string& action);
    std::string_view PreferredDevice() const noexcept { return resolver_.PreferredDevice(); }

    // Preserve press order (including two complete taps in one poll) for dispatch.
    const std::vector<std::string>& Presses() const noexcept { return presses_; }
    const std::set<std::string>& Held() const noexcept { return held_; }
    // Released() includes forced cleanup. ReleaseEdges() preserves ordered,
    // intentional releases, including repeated taps within one poll.
    const std::vector<std::string>& ReleaseEdges() const noexcept { return releaseEdges_; }
    const std::set<std::string>& Released() const noexcept { return released_; }

private:
    void Publish();
    void ResolveAxes() noexcept;

    struct Context
    {
        std::shared_ptr<InputActionMap> map;
        int priority;
        bool exclusive;
    };
    std::map<std::string, Context, std::less<>> contexts_;
    InputActionMapStack stack_;
    InputActionResolver resolver_;
    struct AxisState
    {
        ActionValueType type;
        AxisValue value{};
        unsigned directions = 0;
    };
    struct Source
    {
        std::string name;
        AxisState* axis = nullptr;
        AxisDirection direction = AxisDirection::Analog;
        AxisValue sample{};
        bool derived = false;
        bool observer = false;
    };
    struct PointerDelta
    {
        std::size_t source;
        AxisValue pending{};
    };
    std::vector<PointerDelta> pointerDeltas_;
    std::map<std::string, AxisState, std::less<>> axes_;
    std::vector<Source> sources_;
    std::vector<InputActionEvent> events_;
    std::set<std::string, std::less<>> observedNames_;
    std::set<std::string> keyPresses_, keysHeld_, keysReleased_;
    std::vector<std::string> presses_;
    std::vector<std::string> releaseEdges_;
    std::set<std::string> held_;
    std::set<std::string> released_;
};
// Preserve existing digital-only callers.
using DigitalActionMap = InputActionSet;
} // namespace SagaEngine::Input
