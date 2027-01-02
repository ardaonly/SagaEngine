// SPDX-License-Identifier: MPL-2.0
/// @file CSharpScriptHostStateCallbacks.cpp
/// @brief The calls C# scripts make for state, configuration, input, scenes,
///        sounds and animation.

#include "CSharpScriptHostImpl.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <unordered_set>
#include <nlohmann/json.hpp>
namespace SagaEngine::Scripting
{
namespace
{
NativeCallbackStatus CopyString(const std::string& value, char* buffer, const int length)
{
    if (buffer == nullptr || length <= 0 ||
        value.size() >= static_cast<std::size_t>(length))
        return NativeCallbackStatus::InvalidArgument;
    std::memcpy(buffer, value.data(), value.size());
    buffer[value.size()] = '\0';
    return NativeCallbackStatus::Ok;
}

} // namespace

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::GetStateBoolFromManaged(
    std::int64_t contextHandle, const char* key, int* value)
{
    if (value == nullptr || key == nullptr)
        return NativeCallbackStatus::InvalidArgument;
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr)
        return NativeCallbackStatus::InvalidArgument;
    if (!RequireCapability(*state, kCapabilityStatePort, "State.GetBool"))
        return NativeCallbackStatus::CapabilityDenied;
    if (!RequireStatePort(*state, "State.GetBool"))
        return NativeCallbackStatus::WorldUnavailable;
    auto result = options.statePort->GetBool(StateContext(*state), key);
    if (!result.Succeeded())
    {
        RecordWorldDiagnostics(*state, std::move(result.diagnostics));
        return NativeCallbackStatus::OperationFailed;
    }
    *value = result.value ? 1 : 0;
    return NativeCallbackStatus::Ok;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::AddStateInt32FromManaged(
    std::int64_t contextHandle, const char* key, std::int32_t delta, std::int32_t* value)
{
    if (value == nullptr || key == nullptr)
        return NativeCallbackStatus::InvalidArgument;
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr)
        return NativeCallbackStatus::InvalidArgument;
    if (!RequireCapability(*state, kCapabilityStatePort, "State.AddInt32"))
        return NativeCallbackStatus::CapabilityDenied;
    if (!RequireStatePort(*state, "State.AddInt32"))
        return NativeCallbackStatus::WorldUnavailable;
    auto result = options.statePort->AddInt32(StateContext(*state), key, delta);
    if (!result.Succeeded())
    {
        RecordWorldDiagnostics(*state, std::move(result.diagnostics));
        return NativeCallbackStatus::OperationFailed;
    }
    *value = result.value;
    return NativeCallbackStatus::Ok;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::SetStateBoolFromManaged(
    std::int64_t contextHandle, const char* key, int value)
{
    if (key == nullptr)
        return NativeCallbackStatus::InvalidArgument;
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr)
        return NativeCallbackStatus::InvalidArgument;
    if (!RequireCapability(*state, kCapabilityStatePort, "State.SetBool"))
        return NativeCallbackStatus::CapabilityDenied;
    if (!RequireStatePort(*state, "State.SetBool"))
        return NativeCallbackStatus::WorldUnavailable;
    auto result = options.statePort->SetBool(StateContext(*state), key, value != 0);
    if (!result.Succeeded())
    {
        RecordWorldDiagnostics(*state, std::move(result.diagnostics));
        return NativeCallbackStatus::OperationFailed;
    }
    return NativeCallbackStatus::Ok;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::SetStateStringFromManaged(
    std::int64_t contextHandle, const char* key, const char* value)
{
    if (key == nullptr || value == nullptr)
        return NativeCallbackStatus::InvalidArgument;
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr)
        return NativeCallbackStatus::InvalidArgument;
    if (!RequireCapability(*state, kCapabilityStatePort, "State.SetString"))
        return NativeCallbackStatus::CapabilityDenied;
    if (!RequireStatePort(*state, "State.SetString"))
        return NativeCallbackStatus::WorldUnavailable;
    auto result = options.statePort->SetString(StateContext(*state), key, value);
    if (!result.Succeeded())
    {
        RecordWorldDiagnostics(*state, std::move(result.diagnostics));
        return NativeCallbackStatus::OperationFailed;
    }
    return NativeCallbackStatus::Ok;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::GetConfigurationInt32FromManaged(
    const std::int64_t contextHandle, const char* key, std::int32_t* value)
{
    if (key == nullptr || value == nullptr) return NativeCallbackStatus::InvalidArgument;
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr) return NativeCallbackStatus::InvalidArgument;
    if (!RequireCapability(*state, kCapabilityConfiguration, "Configuration.GetInt32"))
        return NativeCallbackStatus::CapabilityDenied;
    if (state->instanceConfiguration == nullptr) return NativeCallbackStatus::OperationFailed;
    try
    {
        const auto& configuration = *state->instanceConfiguration;
        const auto item = configuration.find(key);
        if (item == configuration.end() || !item->is_number_integer())
            return NativeCallbackStatus::OperationFailed;
        *value = item->get<std::int32_t>();
        return NativeCallbackStatus::Ok;
    }
    catch (const nlohmann::json::exception&)
    {
        return NativeCallbackStatus::OperationFailed;
    }
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::GetConfigurationDoubleFromManaged(
    const std::int64_t contextHandle, const char* key, double* value)
{
    if (key == nullptr || value == nullptr) return NativeCallbackStatus::InvalidArgument;
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr) return NativeCallbackStatus::InvalidArgument;
    if (!RequireCapability(*state, kCapabilityConfiguration, "Configuration.GetDouble"))
        return NativeCallbackStatus::CapabilityDenied;
    if (state->instanceConfiguration == nullptr) return NativeCallbackStatus::OperationFailed;
    try
    {
        const auto& configuration = *state->instanceConfiguration;
        const auto item = configuration.find(key);
        if (item == configuration.end() || !item->is_number())
            return NativeCallbackStatus::OperationFailed;
        *value = item->get<double>();
        return std::isfinite(*value) ? NativeCallbackStatus::Ok
                                     : NativeCallbackStatus::OperationFailed;
    }
    catch (const nlohmann::json::exception&)
    {
        return NativeCallbackStatus::OperationFailed;
    }
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::GetConfigurationStringFromManaged(
    const std::int64_t contextHandle, const char* key, char* buffer, const int length)
{
    if (key == nullptr) return NativeCallbackStatus::InvalidArgument;
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr) return NativeCallbackStatus::InvalidArgument;
    if (!RequireCapability(*state, kCapabilityConfiguration, "Configuration.GetString"))
        return NativeCallbackStatus::CapabilityDenied;
    if (state->instanceConfiguration == nullptr) return NativeCallbackStatus::OperationFailed;
    try
    {
        const auto& configuration = *state->instanceConfiguration;
        const auto item = configuration.find(key);
        return item != configuration.end() && item->is_string()
            ? CopyString(item->get<std::string>(), buffer, length)
            : NativeCallbackStatus::OperationFailed;
    }
    catch (const nlohmann::json::exception&)
    {
        return NativeCallbackStatus::OperationFailed;
    }
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::QueryInputFromManaged(
    const std::int64_t contextHandle, const char* actionId, const int inputState, int* value)
{
    if (actionId == nullptr || value == nullptr || inputState < 0 ||
        inputState > static_cast<int>(ScriptInputContextOperation::IsCursorLocked))
        return NativeCallbackStatus::InvalidArgument;
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr) return NativeCallbackStatus::InvalidArgument;
    const bool context = inputState >= static_cast<int>(ScriptInputContextOperation::Push);
    // Locking the cursor reads the mouse; it opens no input context.
    const bool cursor = inputState >= static_cast<int>(ScriptInputContextOperation::LockCursor);
    if (!RequireCapability(*state, context && !cursor ? "Gameplay.Input.Context" : kCapabilityInput,
                           cursor ? "Input.Cursor" : context ? "Input.Context" : "Input.Query"))
        return NativeCallbackStatus::CapabilityDenied;
    if (options.inputPort == nullptr) return NativeCallbackStatus::WorldUnavailable;
    const auto result = context
        ? options.inputPort->Context(StateContext(*state), actionId,
              static_cast<ScriptInputContextOperation>(inputState))
        : options.inputPort->Query(StateContext(*state), actionId,
              static_cast<ScriptLogicalInputState>(inputState));
    if (!result.Succeeded()) return NativeCallbackStatus::OperationFailed;
    *value = result.value ? 1 : 0;
    return NativeCallbackStatus::Ok;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::InputProfileFromManaged(
    std::int64_t handle, int op, const char* action, const char* device, const char* original,
    const char* value, char* text, int capacity, int* status)
{
    if (!action || !device || !original || !value || !text || capacity <= 0 || !status ||
        op < 0 || op > static_cast<int>(ScriptProfileOperation::Status))
        return NativeCallbackStatus::InvalidArgument;
    auto* state = FindInstanceByContext(handle);
    if (!state) return NativeCallbackStatus::InvalidArgument;
    if (!RequireCapability(*state, "Gameplay.Input.Rebind", "Input.Profile"))
        return NativeCallbackStatus::CapabilityDenied;
    if (!options.inputPort) return NativeCallbackStatus::WorldUnavailable;
    auto result = options.inputPort->Profile(static_cast<ScriptProfileOperation>(op),
        action, device, original, value);
    if (result.value.size() >= static_cast<size_t>(capacity)) return NativeCallbackStatus::InvalidArgument;
    std::memcpy(text, result.value.c_str(), result.value.size() + 1);
    *status = static_cast<int>(result.status);
    return NativeCallbackStatus::Ok;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::GetInputVectorFromManaged(
    const std::int64_t contextHandle, const char* actionId, float* value)
{
    if (!actionId || !value) return NativeCallbackStatus::InvalidArgument;
    auto* state = FindInstanceByContext(contextHandle);
    if (!state) return NativeCallbackStatus::InvalidArgument;
    if (!RequireCapability(*state, kCapabilityInput, "Input.GetVector"))
        return NativeCallbackStatus::CapabilityDenied;
    if (!options.inputPort) return NativeCallbackStatus::WorldUnavailable;
    const auto result = options.inputPort->GetVector(StateContext(*state), actionId);
    if (!result.Succeeded()) return NativeCallbackStatus::OperationFailed;
    value[0] = result.x;
    value[1] = result.y;
    return NativeCallbackStatus::Ok;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::GetInputValueFromManaged(
    const std::int64_t contextHandle, const char* actionId, double* value)
{
    if (actionId == nullptr || value == nullptr) return NativeCallbackStatus::InvalidArgument;
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr) return NativeCallbackStatus::InvalidArgument;
    if (!RequireCapability(*state, kCapabilityInput, "Input.GetValue"))
        return NativeCallbackStatus::CapabilityDenied;
    if (options.inputPort == nullptr) return NativeCallbackStatus::WorldUnavailable;
    const auto result = options.inputPort->GetValue(StateContext(*state), actionId);
    if (!result.Succeeded()) return NativeCallbackStatus::OperationFailed;
    *value = result.value;
    return NativeCallbackStatus::Ok;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::GetStateInt32FromManaged(
    const std::int64_t contextHandle, const char* key, std::int32_t* value)
{
    if (key == nullptr || value == nullptr) return NativeCallbackStatus::InvalidArgument;
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr || !RequireCapability(*state, kCapabilityStatePort, "State.GetInt32"))
        return state == nullptr ? NativeCallbackStatus::InvalidArgument
                                : NativeCallbackStatus::CapabilityDenied;
    if (!RequireStatePort(*state, "State.GetInt32"))
        return NativeCallbackStatus::WorldUnavailable;
    const auto result = options.statePort->GetInt32(StateContext(*state), key);
    if (!result.Succeeded()) return NativeCallbackStatus::OperationFailed;
    *value = result.value;
    return NativeCallbackStatus::Ok;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::GetStateDoubleFromManaged(
    const std::int64_t contextHandle, const char* key, double* value)
{
    if (key == nullptr || value == nullptr) return NativeCallbackStatus::InvalidArgument;
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr || !RequireCapability(*state, kCapabilityStatePort, "State.GetDouble"))
        return state == nullptr ? NativeCallbackStatus::InvalidArgument
                                : NativeCallbackStatus::CapabilityDenied;
    if (!RequireStatePort(*state, "State.GetDouble"))
        return NativeCallbackStatus::WorldUnavailable;
    const auto result = options.statePort->GetDouble(StateContext(*state), key);
    if (!result.Succeeded()) return NativeCallbackStatus::OperationFailed;
    *value = result.value;
    return NativeCallbackStatus::Ok;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::GetStateStringFromManaged(
    const std::int64_t contextHandle, const char* key, char* buffer, const int length)
{
    if (key == nullptr) return NativeCallbackStatus::InvalidArgument;
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr || !RequireCapability(*state, kCapabilityStatePort, "State.GetString"))
        return state == nullptr ? NativeCallbackStatus::InvalidArgument
                                : NativeCallbackStatus::CapabilityDenied;
    if (!RequireStatePort(*state, "State.GetString"))
        return NativeCallbackStatus::WorldUnavailable;
    const auto result = options.statePort->GetString(StateContext(*state), key);
    return result.Succeeded() ? CopyString(result.value, buffer, length)
                              : NativeCallbackStatus::OperationFailed;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::SetStateInt32FromManaged(
    const std::int64_t contextHandle, const char* key, const std::int32_t value)
{
    if (key == nullptr) return NativeCallbackStatus::InvalidArgument;
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr || !RequireCapability(*state, kCapabilityStatePort, "State.SetInt32"))
        return state == nullptr ? NativeCallbackStatus::InvalidArgument
                                : NativeCallbackStatus::CapabilityDenied;
    if (!RequireStatePort(*state, "State.SetInt32"))
        return NativeCallbackStatus::WorldUnavailable;
    return options.statePort->SetInt32(StateContext(*state), key, value).Succeeded()
        ? NativeCallbackStatus::Ok : NativeCallbackStatus::OperationFailed;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::SetStateDoubleFromManaged(
    const std::int64_t contextHandle, const char* key, const double value)
{
    if (key == nullptr || !std::isfinite(value)) return NativeCallbackStatus::InvalidArgument;
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr || !RequireCapability(*state, kCapabilityStatePort, "State.SetDouble"))
        return state == nullptr ? NativeCallbackStatus::InvalidArgument
                                : NativeCallbackStatus::CapabilityDenied;
    if (!RequireStatePort(*state, "State.SetDouble"))
        return NativeCallbackStatus::WorldUnavailable;
    return options.statePort->SetDouble(StateContext(*state), key, value).Succeeded()
        ? NativeCallbackStatus::Ok : NativeCallbackStatus::OperationFailed;
}

NativeCallbackStatus CSharpScriptHost::Impl::ClockFromManaged(
    const std::int64_t contextHandle, const int operation, const double value, double* result)
{
    auto* state = FindInstanceByContext(contextHandle);
    if (!state || !result || operation < 0 || operation > static_cast<int>(ScriptClockOperation::Freeze))
        return NativeCallbackStatus::InvalidArgument;
    if (!RequireCapability(*state, kCapabilityClock, "Clock"))
        return NativeCallbackStatus::CapabilityDenied;
    return options.runtimePort &&
        options.runtimePort->Clock(static_cast<ScriptClockOperation>(operation), value, *result)
        ? NativeCallbackStatus::Ok : NativeCallbackStatus::OperationFailed;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::RequestExitFromManaged(
    const std::int64_t contextHandle)
{
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr) return NativeCallbackStatus::InvalidArgument;
    if (!RequireCapability(*state, kCapabilityRuntimeExit, "Runtime.RequestExit"))
        return NativeCallbackStatus::CapabilityDenied;
    return options.runtimePort != nullptr &&
        options.runtimePort->RequestExit(StateContext(*state)).Succeeded()
        ? NativeCallbackStatus::Ok : NativeCallbackStatus::OperationFailed;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::LoadSceneFromManaged(
    const std::int64_t contextHandle, const char* scene)
{
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr || scene == nullptr) return NativeCallbackStatus::InvalidArgument;
    if (!RequireCapability(*state, kCapabilityLoadScene, "World.LoadScene"))
        return NativeCallbackStatus::CapabilityDenied;
    // A refused scene is the port's to report: the game goes on.
    return options.runtimePort != nullptr &&
        options.runtimePort->LoadScene(StateContext(*state), scene).Succeeded()
        ? NativeCallbackStatus::Ok : NativeCallbackStatus::OperationFailed;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::SoundFromManaged(
    const std::int64_t contextHandle, const char* event, const int operation,
    const std::int64_t entityHandle, const int play, int* result)
{
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr || event == nullptr || result == nullptr || entityHandle < 0 ||
        operation < static_cast<int>(ScriptSoundOperation::Play) ||
        operation > static_cast<int>(ScriptSoundOperation::IsPlaying))
        return NativeCallbackStatus::InvalidArgument;
    if (!RequireCapability(*state, kCapabilitySound, "Sound"))
        return NativeCallbackStatus::CapabilityDenied;
    *result = 0;
    // A game without sound plays nothing, quietly, like one without a speaker.
    if (options.soundPort == nullptr) return NativeCallbackStatus::Ok;
    switch (static_cast<ScriptSoundOperation>(operation))
    {
    case ScriptSoundOperation::Play:
    case ScriptSoundOperation::PlayAt:
    {
        ScriptEntityHandle entity{};
        if (static_cast<ScriptSoundOperation>(operation) == ScriptSoundOperation::PlayAt)
        {
            if (!RequireWorld(*state, "Sound.PlayAt")) return NativeCallbackStatus::WorldUnavailable;
            entity = ScriptEntityHandle{static_cast<std::uint64_t>(entityHandle)};
            if (!options.world->Exists(entity)) return NativeCallbackStatus::InvalidEntity;
        }
        *result = static_cast<int>(options.soundPort->Play(event, entity) & 0x7FFFFFFFu);
        return NativeCallbackStatus::Ok;
    }
    case ScriptSoundOperation::Stop:
        *result = play > 0 && options.soundPort->Stop(static_cast<std::uint32_t>(play)) ? 1 : 0;
        return NativeCallbackStatus::Ok;
    case ScriptSoundOperation::IsPlaying:
        *result = play > 0 && options.soundPort->IsPlaying(static_cast<std::uint32_t>(play)) ? 1 : 0;
        return NativeCallbackStatus::Ok;
    }
    return NativeCallbackStatus::InvalidArgument;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::ClickedFromManaged(
    const std::int64_t contextHandle, std::int64_t* entity)
{
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr || entity == nullptr) return NativeCallbackStatus::InvalidArgument;
    if (!RequireCapability(*state, kCapabilityInput, "Input.Clicked"))
        return NativeCallbackStatus::CapabilityDenied;
    *entity = 0;
    // A game without an input port, such as a headless server, has no clicks.
    if (options.inputPort == nullptr) return NativeCallbackStatus::Ok;
    const auto clicked = options.inputPort->Clicked();
    if (clicked.value != 0 && options.world != nullptr && options.world->Exists(clicked))
        *entity = static_cast<std::int64_t>(clicked.value);
    return NativeCallbackStatus::Ok;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::AnimationFromManaged(
    const std::int64_t contextHandle, const std::int64_t entityHandle, const int operation,
    const char* name, const double speed, int* result)
{
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr || name == nullptr || result == nullptr ||
        operation < static_cast<int>(ScriptAnimationOperation::Play) ||
        operation > static_cast<int>(ScriptAnimationOperation::Progress))
        return NativeCallbackStatus::InvalidArgument;
    const auto kind = static_cast<ScriptAnimationOperation>(operation);
    if (!std::isfinite(speed) || speed < 0.0 || speed > 10.0 ||
        (speed == 0.0 && (kind == ScriptAnimationOperation::Play || kind == ScriptAnimationOperation::Keep ||
                          kind == ScriptAnimationOperation::Once)))
        return NativeCallbackStatus::InvalidArgument;
    if (!RequireCapability(*state, kCapabilityAppearance, "Animation"))
        return NativeCallbackStatus::CapabilityDenied;
    if (!RequireWorld(*state, "Animation")) return NativeCallbackStatus::WorldUnavailable;
    if (entityHandle <= 0)
    {
        RecordInvalidEntityHandle(*state, entityHandle, "Animation");
        return NativeCallbackStatus::InvalidEntity;
    }
    const ScriptEntityHandle entity{static_cast<std::uint64_t>(entityHandle)};
    if (!options.world->Exists(entity)) return NativeCallbackStatus::InvalidEntity;
    *result = 0;
    // A game that draws nothing, such as a headless server, animates nothing.
    auto* port = options.animationPort;
    if (port == nullptr) return NativeCallbackStatus::Ok;
    switch (kind)
    {
    case ScriptAnimationOperation::Play: *result = port->Play(entity, name, speed) ? 1 : 0; break;
    case ScriptAnimationOperation::Stop: *result = port->Stop(entity) ? 1 : 0; break;
    case ScriptAnimationOperation::IsPlaying: *result = port->IsPlaying(entity, name) ? 1 : 0; break;
    case ScriptAnimationOperation::Frame: *result = port->Frame(entity); break;
    case ScriptAnimationOperation::TakeEvent: *result = port->TakeEvent(entity, name) ? 1 : 0; break;
    default:
        if (!port->Character(kind, entity, name, speed, *result)) return NativeCallbackStatus::InvalidArgument;
        break;
    }
    return NativeCallbackStatus::Ok;
}

} // namespace SagaEngine::Scripting
