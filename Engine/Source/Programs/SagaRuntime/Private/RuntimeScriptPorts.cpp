// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeScriptPorts.cpp
/// @brief The input and control ports a Play's scripts use: compiled input,
///        recording, network input, queries and loading scenes.

#include "RuntimeScriptSession.h"

#include "RuntimePlayWarnings.h"
#include <SagaEngine/ServerAuthority/Simulation/MovementPrediction.h>

#include "RuntimeArtifactSession.h"
#include "RuntimeScriptContracts.h"

#include <SagaEngine/ECS/Components/EntityStateComponent.h>
#include <SagaEngine/ECS/Components/TintComponent.h>
#include <SagaEngine/ECS/Components/TransformComponent.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <iterator>
namespace SagaRuntimeApp
{
namespace Scripting = SagaEngine::Scripting;
namespace Play = SagaRuntime::Play;

bool RuntimeScriptInputPort::Compile(const InputMap& input, Compiled& compiled) const
{
    auto& [actions, vectors, primary] = compiled;
    std::set<std::string> authored;
    std::set<std::string> keyContexts{""};
    for (const auto& context : input.contexts)
        if (!actions.DefineContext(context.contextId, context.priority, context.exclusive, context.enabled))
            return false;
    for (const auto& action : input.actions)
    {
        using namespace SagaEngine::Input;
        authored.insert(action.actionId);
        // Share the game's initial layers (for example Global with WASD).
        // Temporary exclusive overlays such as a pause menu keep their input.
        if (action.runtimeRole == "Gameplay" && actions.IsContextActive(action.context))
            keyContexts.insert(action.context);
        if (action.valueType == "Axis2D") vectors.insert(action.actionId);
        else if (action.valueType != "Button" && action.valueType != "Axis1D") return false;
        for (const auto& binding : action.bindings)
        {
            if (action.valueType != "Button")
            {
                const auto type = action.valueType == "Axis2D" ? ActionValueType::Axis2D : ActionValueType::Axis1D;
                const auto source = ParseAxisBinding(type, binding.device, binding.control, binding.direction,
                    {binding.deadZone, binding.saturation, binding.exponent, binding.invertX, binding.invertY});
                if (!source || !actions.BindAxis(action.actionId, type, *source, action.context, action.consumeInput))
                    return false;
                continue;
            }
            const auto control = SagaEngine::Input::ParseDigitalControl(binding.device, binding.control);
            if (!control || !actions.Bind(action.actionId, *control, action.context, action.consumeInput))
                return false;
            auto [it, inserted] = primary.try_emplace(action.actionId, *control);
            if (!inserted && binding.device == "Keyboard" &&
                !std::holds_alternative<SagaEngine::Input::KeyCode>(it->second)) it->second = *control;
        }
    }
    for (const auto& interaction : input.interactions)
    {
        authored.insert(interaction.actionId);
        const auto type = SagaEngine::Input::ParseInteractionType(interaction.type);
        if (!type || !actions.BindInteraction(interaction.actionId, *type, interaction.inputs,
                                               interaction.durationMs, interaction.windowMs)) return false;
    }
    // Rebuild the same set of observations when a player rebinds an action.
    // Empty authored actions also reserve their names. Nothing is added to
    // the project's input map, the dispatch list or the network profile.
    for (const auto& entry : policy_)
        for (const auto& name : entry.second)
        {
            if (authored.contains(name) || actions.IsObservedKey(name)) continue;
            const auto keys = SagaEngine::Input::ParseKeyboardKeys(name);
            if (keys && !actions.ObserveKey(name, *keys, keyContexts)) return false;
        }
    return true;
}

bool RuntimeScriptInputPort::ConnectInput(SagaEngine::Input::InputCommandLayout layout,
                                         std::uint32_t firstServerTick, SendInput send,
                                         std::uint32_t serverHz)
{
    if (network_ || !send || serverHz == 0 || serverHz > 1000) return false;
    auto connection = std::make_unique<Connection>();
    if (!connection->stream.Configure(actions_, std::move(layout))) return false;
    connection->nextTick = firstServerTick;
    connection->serverHz = serverHz;
    connection->send = std::move(send);
    network_ = std::move(connection);
    return true;
}

bool RuntimeScriptInputPort::StartInputRecording(std::uint32_t maxTicks)
{
    if (!network_ || network_->recording) return false;
    auto recording = std::make_unique<SagaEngine::Input::InputReplay>();
    if (recording->Record(network_->stream, network_->serverHz, maxTicks) !=
        SagaEngine::Input::ReplayResult::Ok) return false;
    network_->recording = std::move(recording);
    return true;
}

std::unique_ptr<SagaEngine::Input::InputReplay> RuntimeScriptInputPort::TakeInputRecording() noexcept
{
    if (!network_) return {};
    auto recording = std::move(network_->recording);
    if (recording) recording->Stop();
    return recording;
}

void RuntimeScriptInputPort::StepNetworkInput(std::uint32_t localHz, std::uint32_t earliestTick)
{
    if (!network_ || localHz == 0) return;
    auto& connection = *network_;
    connection.nextTick = std::max(connection.nextTick, earliestTick);
    // Integer resampling avoids drift between a 60 Hz client and e.g. a 64 Hz zone.
    connection.tickRemainder += connection.serverHz;
    while (connection.tickRemainder >= localHz)
    {
        connection.tickRemainder -= localHz;
        const auto tick = connection.nextTick++;
        const auto status = connection.recording
            ? connection.recording->QueueTick(connection.stream, tick, connection.timestampUs, connection.serverHz)
            : connection.stream.QueueTick(tick, connection.timestampUs);
        if (status != SagaEngine::Input::QueueInputResult::Queued &&
            status != SagaEngine::Input::QueueInputResult::Full)
        {
            DisconnectInput(); // A wrapped clock needs a fresh session.
            return;
        }
    }
    FlushNetworkInput();
}

bool RuntimeScriptInputPort::QueueReplayTick(SagaEngine::Input::InputReplay& replay, std::uint32_t target)
{
    using namespace SagaEngine::Input;
    if (!network_ || network_->recording || replay.Mode() != ReplayMode::Playing) return false;
    const auto hz = network_->serverHz;
    const auto time = static_cast<std::uint64_t>(replay.Cursor()) * 1'000'000 / hz;
    return replay.QueueTick(network_->stream, target, time, hz) == QueueInputResult::Queued;
}

void RuntimeScriptInputPort::FlushNetworkInput()
{
    if (network_) network_->stream.FlushZone(network_->send);
}

bool RuntimeScriptInputPort::ReconcileMovement(
    SagaEngine::ServerAuthority::Simulation::MovementPrediction& prediction,
    const SagaEngine::Networking::Packet& packet)
{
    return network_ && prediction.Reconcile(network_->stream, packet);
}

bool RuntimeScriptInputPort::ReceiveInputAck(std::span<const std::uint8_t> frame)
{
    return network_ && network_->stream.ReceiveZoneAck(frame);
}

const SagaEngine::Input::InputActionSet& RuntimeScriptInputPort::Poll(
    const SagaEngine::Input::RawInputFrame& raw, bool cancel, std::string_view injection,
    const SagaEngine::Input::RawInputFrame* physical, std::span<const std::string> buttons)
{
    sampled_ = !cancel;
    keysPending_ = !cancel && !capture_;
    if (network_) network_->timestampUs = raw.frameTimestampUs;
    if (cancel)
    {
        clicked_ = {};
        if (capture_) Profile(ProfileOp::CancelCapture);
        if (network_) network_->stream.CancelInput();
        actions_.Cancel();
        return actions_;
    }
    if (capture_)
    {
        ConsumePointerInput();
        actions_.Advance(raw, true);
        const auto& source = physical ? *physical : raw;
        if (const auto key = SagaEngine::Input::CaptureDigitalControl(source, std::get<1>(*capture_)))
        {
            auto [action, device, original] = std::move(*capture_);
            capture_.reset();
            status_ = *key == "Escape" ? ProfileStatus::Cancelled :
                Profile(ProfileOp::Rebind, action, device, original, *key).status;
        }
        return actions_;
    }
    actions_.Advance(raw);
    for (const auto& button : buttons) actions_.TriggerButton(button);
    if (network_) network_->stream.Sample(actions_);
    if (const auto it = primary_.find(injection); it != primary_.end()) actions_.Tap(it->second);
    actions_.AccumulatePointerDeltas();
    return actions_;
}

Scripting::ScriptStateBoolResult RuntimeScriptInputPort::Context(
    const Scripting::ScriptStateContext& caller, const std::string& name, Operation operation)
{
    Scripting::ScriptStateBoolResult result;
    // The cursor is the game's, not a context's: the host checked that the
    // behavior reads input, and the name is not looked at.
    if (operation == Operation::LockCursor || operation == Operation::UnlockCursor ||
        operation == Operation::IsCursorLocked)
    {
        if (operation != Operation::IsCursorLocked) cursorLocked_ = operation == Operation::LockCursor;
        result.succeeded = true;
        result.value = cursorLocked_;
        return result;
    }
    const auto behavior = contexts_.find(caller.behaviorId);
    if (behavior == contexts_.end()) return result;
    const auto grant = behavior->second.find(name);
    if (grant == behavior->second.end() || !grant->second.contains(operation)) return result;
    switch (operation)
    {
    case Operation::Push: result.value = actions_.PushContext(name); break;
    case Operation::Pop: result.value = actions_.PopContext(name); break;
    case Operation::IsActive: result.value = actions_.IsContextActive(name); break;
    default: return result;
    }
    result.succeeded = true;
    return result;
}

void RuntimeScriptInputPort::Advance(
    std::set<std::string> pressed, std::set<std::string> held, std::set<std::string> released)
{
    // One poll can span several ticks, or several polls can precede a tick.
    // Feed the same pending-edge accumulator used by logical buttons.
    if (std::exchange(keysPending_, false))
        actions_.AppendObservedKeys(pressed, held, released);
    std::set_difference(held_.begin(), held_.end(), held.begin(), held.end(),
        std::inserter(released, released.end()));
    pressed_ = std::move(pressed);
    released_ = std::move(released);
    held_ = std::move(held);
}

void RuntimeScriptInputPort::Accumulate(
    std::set<std::string> pressed, std::set<std::string> held, std::set<std::string> released)
{
    // Snapshot-only clients omit releases. Explicit edges also cover a complete
    // tap or release/repress between two identical held snapshots.
    pressed.merge(pressed_);
    released.merge(released_);
    Advance(std::move(pressed), std::move(held), std::move(released));
}

void RuntimeScriptInputPort::ClearEdges()
{
    pressed_.clear();
    released_.clear();
}

void RuntimeScriptInputPort::Clear()
{
    if (network_) network_->stream.CancelInput();
    sampled_ = false;
    keysPending_ = false;
    ClearEdges();
    held_.clear();
    ConsumePointerInput();
}

void RuntimeScriptInputPort::ConsumePointerInput() noexcept
{
    actions_.ClearPointerDeltas();
    clicked_ = {};
}

bool RuntimeScriptInputPort::Allowed(
    const Scripting::ScriptStateContext& context, const std::string& action) const
{
    const auto behavior = policy_.find(context.behaviorId);
    return behavior != policy_.end() && behavior->second.contains(action);
}

Scripting::ScriptStateBoolResult RuntimeScriptInputPort::Query(
    const Scripting::ScriptStateContext& context, const std::string& action,
    const Scripting::ScriptLogicalInputState state) const
{
    Scripting::ScriptStateBoolResult result;
    if (!Allowed(context, action) || actions_.Axis(action)) return result;
    result.succeeded = true;
    result.value = state == Scripting::ScriptLogicalInputState::Pressed
        ? pressed_.contains(action)
        : state == Scripting::ScriptLogicalInputState::Held
            ? held_.contains(action) : released_.contains(action);
    return result;
}

Scripting::ScriptStateDoubleResult RuntimeScriptInputPort::GetValue(
    const Scripting::ScriptStateContext& context, const std::string& action) const
{
    Scripting::ScriptStateDoubleResult result;
    if (!Allowed(context, action) || vectors_.contains(action) || actions_.IsObservedKey(action)) return result;
    result.succeeded = true;
    const auto axis = actions_.Axis(action);
    result.value = axis ? (sampled_ ? axis->x : 0.0) : (held_.contains(action) ? 1.0 : 0.0);
    return result;
}

Scripting::ScriptInputVectorResult RuntimeScriptInputPort::GetVector(
    const Scripting::ScriptStateContext& context, const std::string& action) const
{
    Scripting::ScriptInputVectorResult result;
    if (!Allowed(context, action) || !vectors_.contains(action)) return result;
    const auto axis = actions_.Axis(action);
    if (!axis) return result;
    result.succeeded = true;
    if (sampled_)
    {
        result.x = axis->x;
        result.y = axis->y;
    }
    return result;
}

bool RuntimeControlPort::Clock(const Scripting::ScriptClockOperation operation, double value, double& result)
{
    using Op = Scripting::ScriptClockOperation;
    if (operation == Op::RealSeconds)
    {
        result = clock_.RealSeconds();
        return true;
    }
    if (operation != Op::Speed)
    {
        if (rule_ == RuntimeSceneRule::PlayersFollowServer) return false;
        switch (operation)
        {
            case Op::SetSpeed: if (!clock_.SetSpeed(value)) return false; break;
            case Op::Resume: clock_.Resume(); break;
            case Op::Freeze: if (!clock_.Freeze(value)) return false; break;
            default: return false;
        }
    }
    result = clock_.Speed();
    return true;
}

Scripting::ScriptHostOperationResult RuntimeControlPort::RequestExit(
    const Scripting::ScriptStateContext&)
{
    requested_ = true;
    Scripting::ScriptHostOperationResult result;
    result.succeeded = true;
    return result;
}

void RuntimeControlPort::SetScenes(std::vector<RuntimeSceneChoice> scenes, const RuntimeSceneRule rule)
{
    scenes_ = std::move(scenes);
    rule_ = rule;
}

namespace
{
/// "Level 2", "level-2.scene" and "Level2" all read "level2": a scene's name
/// as the creator types it, without letter case, spaces or marks.
std::string LooseSceneName(std::string_view name)
{
    constexpr std::string_view ending = ".scene";
    if (name.size() > ending.size() && name.substr(name.size() - ending.size()) == ending)
        name.remove_suffix(ending.size());
    std::string loose;
    for (const char c : name)
        if (std::isalnum(static_cast<unsigned char>(c)))
            loose += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return loose;
}

} // namespace

std::optional<std::size_t> RuntimeControlPort::FindScene(const std::string_view scene) const
{
    if (scene.empty()) return std::nullopt;
    for (const auto field : {&RuntimeSceneChoice::id, &RuntimeSceneChoice::name})
        for (std::size_t index = 0; index < scenes_.size(); ++index)
            if (scenes_[index].*field == scene) return index;
    // The name as the creator wrote it, such as "Level 2" for Level2.sagascene,
    // when it fits only one scene.
    const auto wanted = LooseSceneName(scene);
    if (wanted.empty()) return std::nullopt;
    std::optional<std::size_t> found;
    for (std::size_t index = 0; index < scenes_.size(); ++index)
        if (LooseSceneName(scenes_[index].id) == wanted || LooseSceneName(scenes_[index].name) == wanted)
        {
            if (found && *found != index) return std::nullopt;
            found = index;
        }
    return found;
}

std::string RuntimeControlPort::SceneNames() const
{
    std::string known;
    for (const auto& choice : scenes_)
        known += (known.empty() ? "" : ", ") + (choice.name.empty() ? choice.id : choice.name);
    return known;
}

void RuntimeControlPort::Report(
    const std::string& behavior, const std::string& scene, const std::string& problem)
{
    // A behavior may ask every frame; say it once.
    if (!reported_.emplace(behavior, scene).second) return;
    WarnPlay("script error", "Runtime.Script.SceneUnavailable",
        behavior + ": World.LoadScene(\"" + scene + "\"): " + problem, behavior);
}

Scripting::ScriptHostOperationResult RuntimeControlPort::LoadScene(
    const Scripting::ScriptStateContext& context, const std::string& scene)
{
    Scripting::ScriptHostOperationResult result;
    if (rule_ == RuntimeSceneRule::PlayersFollowServer)
        Report(context.behaviorId, scene, "only the server changes the scene; players follow it.");
    else if (rule_ == RuntimeSceneRule::EvidenceRun)
        Report(context.behaviorId, scene, "a scripted evidence run stays in its scene.");
    // No name means the scene that is running, for a script that restarts it.
    else if (const auto found = FindScene(scene.empty() ? current_ : scene))
    {
        scene_ = found;
        result.succeeded = true;
    }
    else
        Report(context.behaviorId, scene, "the project has no scene with this name. Its scenes: " +
            SceneNames() + ".");
    return result;
}

} // namespace SagaRuntimeApp
