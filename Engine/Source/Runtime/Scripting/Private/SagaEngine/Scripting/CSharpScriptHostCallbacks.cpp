// SPDX-License-Identifier: MPL-2.0
/// @file CSharpScriptHostCallbacks.cpp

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
}

void CSharpScriptHost::Impl::RecordDiagnostic(InstanceState& state, ScriptDiagnostic diagnostic)
{
    if (diagnostic.scriptId.empty())
    {
        diagnostic.scriptId = state.scriptId;
    }
    diagnostic.metadata["classId"] = state.classId;
    diagnostic.metadata["scriptId"] = state.scriptId;
    state.pendingDiagnostics.push_back(std::move(diagnostic));
    if (updateBatchActive)
    {
        updateBatchAbort = 1;
    }
}

[[nodiscard]] bool CSharpScriptHost::Impl::RequireCapability(InstanceState& state,
                                                             std::string_view capability,
                                                             std::string_view operation)
{
    if (capability == kCapabilityStatePort && options.grantStatePortAccess)
    {
        return true;
    }
    for (const auto hit : state.grantedCapabilityHits)
    {
        if (hit == capability)
            return true;
    }
    const std::string capabilityName(capability);
    const bool granted =
        state.grantedCapabilities.contains(capabilityName) ||
        ((capability == kCapabilityTransformRead || capability == kCapabilityTransformWrite) &&
         state.grantedCapabilities.contains(std::string(kCapabilityTransformReadWrite)));
    if (granted)
    {
        // Callers pass the static capability constants, so the view stays valid.
        state.grantedCapabilityHits.push_back(capability);
        return true;
    }

    auto diagnostic = MakeDiagnostic(
        ScriptHostDiagnostics::ScriptCapabilityDenied,
        "Script capability denied",
        "Managed script attempted an engine operation without a granted capability.");
    diagnostic.metadata["capability"] = std::string(capability);
    diagnostic.metadata["operation"] = std::string(operation);
    RecordDiagnostic(state, std::move(diagnostic));
    return false;
}

[[nodiscard]] bool CSharpScriptHost::Impl::AdmitOperation(
    InstanceState& state, const SagaShared::Api::SagaOperationId& operationId,
    const std::string_view runtimeBinding)
{
    if (state.operationCatalog != nullptr)
    {
        for (const auto& admitted : state.admittedOperationIds)
        {
            if (admitted == operationId.value)
                return true;
        }
        const auto decision = OperationAdmissionEvaluator::Evaluate(
            {*state.operationCatalog, state.grantedCapabilities,
             state.packageGenerationId, state.packageGenerationHash,
             runtimeBinding}, operationId);
        if (decision.allowed)
        {
            // Catalog, grants and generation are fixed per instance, so the
            // decision for this operation cannot change later.
            state.admittedOperationIds.push_back(operationId.value);
            return true;
        }
        auto diagnostic = MakeDiagnostic(
            ScriptHostDiagnostics::OperationAdmissionDenied,
            "Semantic operation denied",
            "Managed script operation was denied by the verified semantic operation policy.");
        diagnostic.metadata["operationId"] = operationId.value;
        diagnostic.metadata["denialReason"] = std::string(ToString(decision.failure));
        if (!decision.missingCapability.empty())
            diagnostic.metadata["capability"] = std::string(decision.missingCapability);
        RecordDiagnostic(state, std::move(diagnostic));
        return false;
    }
    // The manifest-based package loader predates verified generations. Keep its
    // bounded transform capability behavior while canonical launches require the
    // verified semantic catalog above. Unknown operations still fail closed.
    if (operationId.value == kGetPositionOperation.value)
        return RequireCapability(state, kCapabilityTransformRead, "Entity.GetPosition");
    if (operationId.value == kSetPositionOperation.value)
        return RequireCapability(state, kCapabilityTransformWrite, "Entity.SetPosition");
    auto diagnostic = MakeDiagnostic(
        ScriptHostDiagnostics::OperationAdmissionDenied,
        "Semantic operation denied",
        "Managed script operation has no verified semantic operation catalog.");
    diagnostic.metadata["operationId"] = operationId.value;
    diagnostic.metadata["denialReason"] = "UnknownOperation";
    RecordDiagnostic(state, std::move(diagnostic));
    return false;
}

[[nodiscard]] bool CSharpScriptHost::Impl::RequireWorld(InstanceState& state, std::string_view operation)
{
    if (options.world != nullptr)
    {
        return true;
    }

    auto diagnostic = MakeDiagnostic(
        ScriptHostDiagnostics::ScriptWorldUnavailable,
        "Script world unavailable",
        "Managed script attempted a world operation without an engine world facade.");
    diagnostic.metadata["operation"] = std::string(operation);
    RecordDiagnostic(state, std::move(diagnostic));
    return false;
}

[[nodiscard]] bool CSharpScriptHost::Impl::RequireStatePort(InstanceState& state,
                                                            std::string_view operation)
{
    if (options.statePort != nullptr)
    {
        return true;
    }
    auto diagnostic = MakeDiagnostic(
        ScriptHostDiagnostics::ScriptStatePortUnavailable,
        "Script state port unavailable",
        "Managed script attempted a state operation without an application state facade.");
    diagnostic.metadata["operation"] = std::string(operation);
    RecordDiagnostic(state, std::move(diagnostic));
    return false;
}

void CSharpScriptHost::Impl::RecordInvalidEntityHandle(InstanceState& state,
                                                       const std::int64_t entityHandle,
                                                       std::string operation)
{
    auto diagnostic = MakeDiagnostic(
        ScriptHostDiagnostics::InvalidEntityHandle,
        "Invalid script entity handle",
        "Managed script attempted an entity operation with an invalid entity handle.");
    diagnostic.metadata["entityHandle"] = std::to_string(entityHandle);
    diagnostic.metadata["operation"] = std::move(operation);
    RecordDiagnostic(state, std::move(diagnostic));
}

void CSharpScriptHost::Impl::RecordWorldDiagnostics(InstanceState& state,
                                                    std::vector<ScriptDiagnostic> diagnostics)
{
    if (diagnostics.empty())
    {
        auto diagnostic = MakeDiagnostic(ScriptHostDiagnostics::LifecycleFailed,
                                         "Script world operation failed",
                                         "Script world facade rejected a managed operation.");
        RecordDiagnostic(state, std::move(diagnostic));
        return;
    }

    for (auto& diagnostic : diagnostics)
    {
        RecordDiagnostic(state, std::move(diagnostic));
    }
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::LogFromManaged(
    const std::int64_t contextHandle, const int level, const char* message)
{
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr)
    {
        return NativeCallbackStatus::InvalidArgument;
    }

    if (options.logSink)
    {
        ScriptLogEvent event;
        event.instance.value = contextToInstance[contextHandle];
        event.scriptId = state->scriptId;
        event.level = level == 1 ? ScriptLogLevel::Warn
                                 : (level == 2 ? ScriptLogLevel::Error : ScriptLogLevel::Info);
        event.message = message == nullptr ? std::string{} : std::string(message);
        options.logSink(event);
    }

    return NativeCallbackStatus::Ok;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::CreateEntityFromManaged(
    const std::int64_t contextHandle, const char* name, std::int64_t* entityHandle)
{
    if (entityHandle == nullptr)
    {
        return NativeCallbackStatus::InvalidArgument;
    }
    *entityHandle = 0;

    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr)
    {
        return NativeCallbackStatus::InvalidArgument;
    }

    if (!RequireCapability(*state, kCapabilityCreateEntity, "World.CreateEntity"))
    {
        return NativeCallbackStatus::CapabilityDenied;
    }
    if (!RequireWorld(*state, "World.CreateEntity"))
    {
        return NativeCallbackStatus::WorldUnavailable;
    }

    auto result = options.world->CreateEntity(name == nullptr ? std::string{} : std::string(name));
    if (!result.Succeeded())
    {
        RecordWorldDiagnostics(*state, std::move(result.diagnostics));
        return NativeCallbackStatus::OperationFailed;
    }

    *entityHandle = static_cast<std::int64_t>(result.entity.value);
    return NativeCallbackStatus::Ok;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::SetPositionFromManaged(
    const std::int64_t contextHandle,
    const std::int64_t entityHandle,
    const float x,
    const float y,
    const float z)
{
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr)
    {
        return NativeCallbackStatus::InvalidArgument;
    }

    if (!AdmitOperation(*state, kSetPositionOperation, "Entity.SetPosition"))
    {
        return NativeCallbackStatus::CapabilityDenied;
    }
    if (!RequireWorld(*state, "Entity.SetPosition"))
    {
        return NativeCallbackStatus::WorldUnavailable;
    }
    if (entityHandle <= 0)
    {
        RecordInvalidEntityHandle(*state, entityHandle, "Entity.SetPosition");
        return NativeCallbackStatus::InvalidEntity;
    }

    auto result = options.world->SetPosition(
        ScriptEntityHandle{static_cast<std::uint64_t>(entityHandle)}, ScriptVector3{x, y, z});
    if (!result.Succeeded())
    {
        RecordWorldDiagnostics(*state, std::move(result.diagnostics));
        return NativeCallbackStatus::InvalidEntity;
    }

    return NativeCallbackStatus::Ok;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::GetPositionFromManaged(
    const std::int64_t contextHandle, const std::int64_t entityHandle, float* x, float* y, float* z,
    const bool worldSpace)
{
    if (x == nullptr || y == nullptr || z == nullptr)
    {
        return NativeCallbackStatus::InvalidArgument;
    }

    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr)
    {
        return NativeCallbackStatus::InvalidArgument;
    }

    if (!AdmitOperation(*state, kGetPositionOperation, "Entity.GetPosition"))
    {
        return NativeCallbackStatus::CapabilityDenied;
    }
    if (!RequireWorld(*state, "Entity.GetPosition"))
    {
        return NativeCallbackStatus::WorldUnavailable;
    }
    if (entityHandle <= 0)
    {
        RecordInvalidEntityHandle(*state, entityHandle, "Entity.GetPosition");
        return NativeCallbackStatus::InvalidEntity;
    }

    const ScriptEntityHandle entity{static_cast<std::uint64_t>(entityHandle)};
    auto result = worldSpace ? options.world->GetWorldPosition(entity) : options.world->GetPosition(entity);
    if (!result.Succeeded())
    {
        RecordWorldDiagnostics(*state, std::move(result.diagnostics));
        return NativeCallbackStatus::InvalidEntity;
    }

    *x = result.position.x;
    *y = result.position.y;
    *z = result.position.z;
    return NativeCallbackStatus::Ok;
}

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

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::RaycastFromManaged(
    const std::int64_t contextHandle, const float* ray, const float maxDistance,
    const std::int64_t ignoreEntity, std::int64_t* hitEntity, float* hitValues)
{
    if (ray == nullptr || hitEntity == nullptr || hitValues == nullptr || ignoreEntity < 0 ||
        !std::isfinite(maxDistance) || !(maxDistance > 0.0F))
        return NativeCallbackStatus::InvalidArgument;
    for (int index = 0; index < 6; ++index)
        if (!std::isfinite(ray[index])) return NativeCallbackStatus::InvalidArgument;
    *hitEntity = 0;
    std::fill(hitValues, hitValues + 7, 0.0F);
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr) return NativeCallbackStatus::InvalidArgument;
    if (!RequireCapability(*state, kCapabilityPhysics, "Physics.Raycast"))
        return NativeCallbackStatus::CapabilityDenied;
    if (!RequireWorld(*state, "Physics.Raycast")) return NativeCallbackStatus::WorldUnavailable;

    auto result = options.world->Raycast({ray[0], ray[1], ray[2]}, {ray[3], ray[4], ray[5]},
        maxDistance, ScriptEntityHandle{static_cast<std::uint64_t>(ignoreEntity)});
    if (!result.Succeeded())
    {
        RecordWorldDiagnostics(*state, std::move(result.diagnostics));
        return NativeCallbackStatus::OperationFailed;
    }
    if (!result.hit) return NativeCallbackStatus::Ok;
    *hitEntity = static_cast<std::int64_t>(result.entity.value);
    const float values[7] = {result.point.x, result.point.y, result.point.z,
        result.normal.x, result.normal.y, result.normal.z, result.distance};
    std::copy(values, values + 7, hitValues);
    return NativeCallbackStatus::Ok;
}

NativeCallbackStatus CSharpScriptHost::Impl::MatchesEntityFromManaged(
    std::int64_t contextHandle, std::int64_t handle, int mask)
{
    auto* state = FindInstanceByContext(contextHandle);
    if (!state || handle <= 0 || (mask & ~ScriptAllComponents)) return NativeCallbackStatus::InvalidArgument;
    if (mask && !RequireCapability(*state, kCapabilityEntityLookup, "Entity.Has"))
        return NativeCallbackStatus::CapabilityDenied;
    if (!options.world) return NativeCallbackStatus::WorldUnavailable;
    const ScriptEntityHandle entity{static_cast<std::uint64_t>(handle)};
    const bool matches = mask ? options.world->HasComponents(entity, mask) : options.world->Exists(entity);
    return matches ? NativeCallbackStatus::Ok : NativeCallbackStatus::InvalidEntity;
}

NativeCallbackStatus CSharpScriptHost::Impl::GetParentFromManaged(
    std::int64_t contextHandle, std::int64_t handle, std::int64_t* parent)
{
    if (!parent || handle <= 0) return NativeCallbackStatus::InvalidArgument;
    *parent = 0;
    auto* state = FindInstanceByContext(contextHandle);
    if (!state) return NativeCallbackStatus::InvalidArgument;
    if (!RequireCapability(*state, kCapabilityEntityLookup, "Entity.Parent"))
        return NativeCallbackStatus::CapabilityDenied;
    if (!RequireWorld(*state, "Entity.Parent")) return NativeCallbackStatus::WorldUnavailable;
    const ScriptEntityHandle entity{static_cast<std::uint64_t>(handle)};
    if (!options.world->Exists(entity)) return NativeCallbackStatus::InvalidEntity;
    *parent = static_cast<std::int64_t>(options.world->Parent(entity).value);
    return NativeCallbackStatus::Ok;
}

NativeCallbackStatus CSharpScriptHost::Impl::QueryEntitiesFromManaged(
    std::int64_t contextHandle, const char* classId, int mask, std::int64_t root, int flags,
    std::int64_t* entities, int capacity, int* total)
{
    // Matches HierarchyQueryFlags in LowLevel.cs.
    constexpr int includeSelf = 1;
    constexpr int parents = 2;
    if (root < 0 || (flags & ~(includeSelf | parents)) || (!root && flags) ||
        (!classId && !mask) || (mask & ~ScriptAllComponents) || !total || capacity < 0 ||
        (!entities && capacity > 0))
        return NativeCallbackStatus::InvalidArgument;
    *total = 0;
    auto* state = FindInstanceByContext(contextHandle);
    if (!state) return NativeCallbackStatus::InvalidArgument;
    const auto* operation = !root ? "World.Query" :
        (flags & parents) ? "GameObject.QueryInParents" : "GameObject.QueryInChildren";
    if (!RequireCapability(*state, kCapabilityEntityLookup, operation))
        return NativeCallbackStatus::CapabilityDenied;
    if (!RequireWorld(*state, operation)) return NativeCallbackStatus::WorldUnavailable;

    const auto emit = [&](ScriptEntityHandle entity) {
        if (*total < capacity) entities[*total] = static_cast<std::int64_t>(entity.value);
        ++*total;
    };
    const auto byClass = classId ? instancesByClass.find(classId) : instancesByClass.end();
    if (classId && byClass == instancesByClass.end()) return NativeCallbackStatus::Ok;

    std::unordered_set<std::uint64_t> scoped;
    if (root)
    {
        const ScriptEntityHandle origin{static_cast<std::uint64_t>(root)};
        if (flags & parents)
        {
            for (const auto entity : options.world->QueryInParents(origin, mask, (flags & includeSelf) != 0))
                if (!classId || byClass->second.countByEntity.contains(entity.value)) emit(entity);
            return NativeCallbackStatus::Ok;
        }
        const auto rows = options.world->QueryInChildren(origin, mask, (flags & includeSelf) != 0);
        if (!classId)
        {
            for (const auto entity : rows) emit(entity);
            return NativeCallbackStatus::Ok;
        }
        if (rows.empty()) return NativeCallbackStatus::Ok;
        scoped.reserve(rows.size());
        for (const auto entity : rows) scoped.insert(entity.value);
    }
    else if (!classId)
    {
        for (const auto entity : options.world->QueryComponents(mask)) emit(entity);
        return NativeCallbackStatus::Ok;
    }

    for (const auto& member : byClass->second.ordered)
    {
        const auto entity = member.entity;
        if (root && !scoped.contains(entity.value)) continue;
        if (!entity.value || !options.world->Exists(entity)) continue;
        if (root || !mask || options.world->HasComponents(entity, mask)) emit(entity);
    }
    return NativeCallbackStatus::Ok;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::GetTouchingFromManaged(
    const std::int64_t contextHandle, const std::int64_t entityHandle, std::int64_t* entities,
    const int capacity, int* total)
{
    if (entityHandle <= 0 || total == nullptr || capacity < 0 ||
        (entities == nullptr && capacity > 0))
        return NativeCallbackStatus::InvalidArgument;
    *total = 0;
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr) return NativeCallbackStatus::InvalidArgument;
    if (!RequireCapability(*state, kCapabilityPhysics, "Physics.Touching"))
        return NativeCallbackStatus::CapabilityDenied;
    if (!RequireWorld(*state, "Physics.Touching")) return NativeCallbackStatus::WorldUnavailable;

    // A removed object touches nothing; asking about it is not an error.
    const ScriptEntityHandle entity{static_cast<std::uint64_t>(entityHandle)};
    if (!options.world->Exists(entity)) return NativeCallbackStatus::Ok;
    auto result = options.world->Touching(entity);
    if (!result.Succeeded())
    {
        RecordWorldDiagnostics(*state, std::move(result.diagnostics));
        return NativeCallbackStatus::InvalidEntity;
    }
    int found = 0;
    for (const auto other : result.entities)
    {
        if (found < capacity) entities[found] = static_cast<std::int64_t>(other.value);
        ++found;
    }
    *total = found;
    return NativeCallbackStatus::Ok;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::RequestUseFromManaged(
    const std::int64_t contextHandle, const std::int64_t entityHandle)
{
    auto* state = FindInstanceByContext(contextHandle);
    if (!state || entityHandle <= 0) return NativeCallbackStatus::InvalidArgument;
    if (!RequireCapability(*state, kCapabilityInteraction, "GameObject.RequestUse"))
        return NativeCallbackStatus::CapabilityDenied;
    if (!RequireWorld(*state, "GameObject.RequestUse")) return NativeCallbackStatus::WorldUnavailable;
    const ScriptEntityHandle entity{static_cast<std::uint64_t>(entityHandle)};
    if (!options.world->Exists(entity)) return NativeCallbackStatus::InvalidEntity;
    return options.world->RequestUse(entity) ? NativeCallbackStatus::Ok : NativeCallbackStatus::OperationFailed;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::MoveCharacterFromManaged(
    const std::int64_t contextHandle, const std::int64_t entityHandle, const float x,
    const float y, const float z, float* values, int* flags)
{
    if (entityHandle <= 0 || values == nullptr || flags == nullptr || !std::isfinite(x) ||
        !std::isfinite(y) || !std::isfinite(z))
        return NativeCallbackStatus::InvalidArgument;
    std::fill(values, values + 6, 0.0F);
    *flags = 0;
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr) return NativeCallbackStatus::InvalidArgument;
    if (!RequireCapability(*state, kCapabilityPhysics, "Physics.MoveCharacter"))
        return NativeCallbackStatus::CapabilityDenied;
    if (!RequireWorld(*state, "Physics.MoveCharacter")) return NativeCallbackStatus::WorldUnavailable;

    // A removed object goes nowhere; moving it is not an error.
    const ScriptEntityHandle entity{static_cast<std::uint64_t>(entityHandle)};
    if (!options.world->Exists(entity)) return NativeCallbackStatus::InvalidEntity;
    auto result = options.world->MoveCharacter(entity, {x, y, z});
    if (!result.Succeeded())
    {
        RecordWorldDiagnostics(*state, std::move(result.diagnostics));
        return NativeCallbackStatus::OperationFailed;
    }
    const float written[6] = {result.position.x, result.position.y, result.position.z,
        result.groundNormal.x, result.groundNormal.y, result.groundNormal.z};
    std::copy(written, written + 6, values);
    *flags = (result.grounded ? 1 : 0) | (result.hitWall ? 2 : 0) |
             (result.hitCeiling ? 4 : 0) | (result.crushed ? 8 : 0);
    return NativeCallbackStatus::Ok;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::CloneEntityFromManaged(
    const std::int64_t contextHandle, const std::int64_t sourceHandle, std::int64_t* copyHandle)
{
    if (sourceHandle <= 0 || copyHandle == nullptr) return NativeCallbackStatus::InvalidArgument;
    *copyHandle = 0;
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr) return NativeCallbackStatus::InvalidArgument;
    if (!RequireCapability(*state, kCapabilityCreateEntity, "World.Clone"))
        return NativeCallbackStatus::CapabilityDenied;
    if (!RequireWorld(*state, "World.Clone")) return NativeCallbackStatus::WorldUnavailable;

    // A removed object cannot be copied; the script gets no object back.
    const ScriptEntityHandle source{static_cast<std::uint64_t>(sourceHandle)};
    if (!options.world->Exists(source)) return NativeCallbackStatus::InvalidEntity;
    auto result = options.world->CloneEntity(source);
    if (!result.Succeeded())
    {
        RecordWorldDiagnostics(*state, std::move(result.diagnostics));
        return NativeCallbackStatus::OperationFailed;
    }
    *copyHandle = static_cast<std::int64_t>(result.entity.value);
    return NativeCallbackStatus::Ok;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::EntityExistsFromManaged(
    const std::int64_t contextHandle, const std::int64_t entityHandle, int* exists)
{
    if (exists == nullptr) return NativeCallbackStatus::InvalidArgument;
    *exists = 0;
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr) return NativeCallbackStatus::InvalidArgument;
    if (!RequireWorld(*state, "Entity.Exists")) return NativeCallbackStatus::WorldUnavailable;
    *exists = entityHandle > 0 &&
        options.world->Exists(ScriptEntityHandle{static_cast<std::uint64_t>(entityHandle)}) ? 1 : 0;
    return NativeCallbackStatus::Ok;
}

namespace
{
/// Shared argument check for the batch position calls.
[[nodiscard]] bool ValidBatch(const std::int64_t* entities, const int count,
                              const void* positions) noexcept
{
    return count >= 0 && count <= std::numeric_limits<int>::max() / 3 &&
           (count == 0 || (entities != nullptr && positions != nullptr));
}
} // namespace

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::GetEntityPositionsFromManaged(
    const std::int64_t contextHandle, const std::int64_t* entities, const int count,
    float* positions)
{
    if (!ValidBatch(entities, count, positions)) return NativeCallbackStatus::InvalidArgument;
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr) return NativeCallbackStatus::InvalidArgument;
    if (!AdmitOperation(*state, kGetPositionOperation, "Entity.GetPosition"))
        return NativeCallbackStatus::CapabilityDenied;
    if (!RequireWorld(*state, "Entity.GetPosition")) return NativeCallbackStatus::WorldUnavailable;

    for (int index = 0; index < count; ++index)
    {
        if (entities[index] <= 0)
        {
            RecordInvalidEntityHandle(*state, entities[index], "Entity.GetPosition");
            return NativeCallbackStatus::InvalidEntity;
        }
        auto result = options.world->GetPosition(
            ScriptEntityHandle{static_cast<std::uint64_t>(entities[index])});
        if (!result.Succeeded())
        {
            RecordWorldDiagnostics(*state, std::move(result.diagnostics));
            return NativeCallbackStatus::InvalidEntity;
        }
        positions[index * 3] = result.position.x;
        positions[index * 3 + 1] = result.position.y;
        positions[index * 3 + 2] = result.position.z;
    }
    return NativeCallbackStatus::Ok;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::SetEntityPositionsFromManaged(
    const std::int64_t contextHandle, const std::int64_t* entities, const int count,
    const float* positions)
{
    if (!ValidBatch(entities, count, positions)) return NativeCallbackStatus::InvalidArgument;
    for (int index = 0; index < count * 3; ++index)
        if (!std::isfinite(positions[index])) return NativeCallbackStatus::InvalidArgument;
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr) return NativeCallbackStatus::InvalidArgument;
    if (!AdmitOperation(*state, kSetPositionOperation, "Entity.SetPosition"))
        return NativeCallbackStatus::CapabilityDenied;
    if (!RequireWorld(*state, "Entity.SetPosition")) return NativeCallbackStatus::WorldUnavailable;

    // an old query can still hold a destroyed object so check the whole batch first
    for (int index = 0; index < count; ++index)
    {
        if (entities[index] <= 0 ||
            !options.world->Exists(ScriptEntityHandle{static_cast<std::uint64_t>(entities[index])}))
        {
            RecordInvalidEntityHandle(*state, entities[index], "Entity.SetPosition");
            return NativeCallbackStatus::InvalidEntity;
        }
    }
    for (int index = 0; index < count; ++index)
    {
        auto result = options.world->SetPosition(
            ScriptEntityHandle{static_cast<std::uint64_t>(entities[index])},
            ScriptVector3{positions[index * 3], positions[index * 3 + 1], positions[index * 3 + 2]});
        if (!result.Succeeded())
        {
            RecordWorldDiagnostics(*state, std::move(result.diagnostics));
            return NativeCallbackStatus::InvalidEntity;
        }
    }
    return NativeCallbackStatus::Ok;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::FindEntityFromManaged(
    const std::int64_t contextHandle, const char* stableId, std::int64_t* entityHandle)
{
    if (stableId == nullptr || entityHandle == nullptr)
        return NativeCallbackStatus::InvalidArgument;
    *entityHandle = 0;
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr) return NativeCallbackStatus::InvalidArgument;
    if (!RequireCapability(*state, kCapabilityEntityLookup, "World.FindEntity"))
        return NativeCallbackStatus::CapabilityDenied;
    if (!RequireWorld(*state, "World.FindEntity"))
        return NativeCallbackStatus::WorldUnavailable;
    const auto result = options.world->FindEntity(stableId);
    if (!result.Succeeded()) return NativeCallbackStatus::InvalidEntity;
    *entityHandle = static_cast<std::int64_t>(result.entity.value);
    return NativeCallbackStatus::Ok;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::SetEntityActiveFromManaged(
    const std::int64_t contextHandle, const std::int64_t entityHandle, const int active)
{
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr || entityHandle <= 0) return NativeCallbackStatus::InvalidArgument;
    if (!RequireCapability(*state, kCapabilityEntityActive, "Entity.SetActive"))
        return NativeCallbackStatus::CapabilityDenied;
    if (!RequireWorld(*state, "Entity.SetActive"))
        return NativeCallbackStatus::WorldUnavailable;
    return options.world->SetActive(
               {static_cast<std::uint64_t>(entityHandle)}, active != 0).Succeeded()
        ? NativeCallbackStatus::Ok : NativeCallbackStatus::InvalidEntity;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::GetEntityActiveFromManaged(
    const std::int64_t contextHandle, const std::int64_t entityHandle, int* active)
{
    if (active == nullptr) return NativeCallbackStatus::InvalidArgument;
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr || entityHandle <= 0) return NativeCallbackStatus::InvalidArgument;
    if (!RequireCapability(*state, kCapabilityEntityActive, "Entity.GetActive"))
        return NativeCallbackStatus::CapabilityDenied;
    if (!RequireWorld(*state, "Entity.GetActive"))
        return NativeCallbackStatus::WorldUnavailable;
    const auto result =
        options.world->GetActive({static_cast<std::uint64_t>(entityHandle)});
    if (!result.Succeeded()) return NativeCallbackStatus::InvalidEntity;
    *active = result.value ? 1 : 0;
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
        operation > static_cast<int>(ScriptAnimationOperation::TakeEvent))
        return NativeCallbackStatus::InvalidArgument;
    const auto kind = static_cast<ScriptAnimationOperation>(operation);
    if (kind == ScriptAnimationOperation::Play && !(std::isfinite(speed) && speed > 0.0 && speed <= 10.0))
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
    }
    return NativeCallbackStatus::Ok;
}

int CSharpScriptHost::Impl::LogCallback(const std::int64_t contextHandle,
                                        const int level,
                                        const char* message) noexcept
{
    try
    {
        auto* impl = LookupContext(contextHandle);
        return impl == nullptr
                   ? static_cast<int>(NativeCallbackStatus::InvalidArgument)
                   : static_cast<int>(impl->LogFromManaged(contextHandle, level, message));
    }
    catch (...)
    {
        return static_cast<int>(NativeCallbackStatus::OperationFailed);
    }
}

int CSharpScriptHost::Impl::CreateEntityCallback(const std::int64_t contextHandle,
                                                 const char* name,
                                                 std::int64_t* entityHandle) noexcept
{
    try
    {
        auto* impl = LookupContext(contextHandle);
        return impl == nullptr
                   ? static_cast<int>(NativeCallbackStatus::InvalidArgument)
                   : static_cast<int>(
                         impl->CreateEntityFromManaged(contextHandle, name, entityHandle));
    }
    catch (...)
    {
        return static_cast<int>(NativeCallbackStatus::OperationFailed);
    }
}

int CSharpScriptHost::Impl::SetPositionCallback(const std::int64_t contextHandle,
                                                const std::int64_t entityHandle,
                                                const float x,
                                                const float y,
                                                const float z) noexcept
{
    try
    {
        auto* impl = LookupContext(contextHandle);
        return impl == nullptr
                   ? static_cast<int>(NativeCallbackStatus::InvalidArgument)
                   : static_cast<int>(
                         impl->SetPositionFromManaged(contextHandle, entityHandle, x, y, z));
    }
    catch (...)
    {
        return static_cast<int>(NativeCallbackStatus::OperationFailed);
    }
}

int CSharpScriptHost::Impl::GetPositionCallback(const std::int64_t contextHandle,
                                                const std::int64_t entityHandle,
                                                float* x,
                                                float* y,
                                                float* z) noexcept
{
    try
    {
        auto* impl = LookupContext(contextHandle);
        return impl == nullptr
                   ? static_cast<int>(NativeCallbackStatus::InvalidArgument)
                   : static_cast<int>(
                         impl->GetPositionFromManaged(contextHandle, entityHandle, x, y, z));
    }
    catch (...)
    {
        return static_cast<int>(NativeCallbackStatus::OperationFailed);
    }
}

int CSharpScriptHost::Impl::GetStateBoolCallback(std::int64_t contextHandle,
                                                 const char* key,
                                                 int* value) noexcept
{
    try
    {
        auto* impl = LookupContext(contextHandle);
        return impl == nullptr
                   ? 1
                   : static_cast<int>(impl->GetStateBoolFromManaged(contextHandle, key, value));
    }
    catch (...)
    {
        return static_cast<int>(NativeCallbackStatus::OperationFailed);
    }
}

int CSharpScriptHost::Impl::AddStateInt32Callback(std::int64_t contextHandle,
                                                  const char* key,
                                                  std::int32_t delta,
                                                  std::int32_t* value) noexcept
{
    try
    {
        auto* impl = LookupContext(contextHandle);
        return impl == nullptr
                   ? 1
                   : static_cast<int>(
                         impl->AddStateInt32FromManaged(contextHandle, key, delta, value));
    }
    catch (...)
    {
        return static_cast<int>(NativeCallbackStatus::OperationFailed);
    }
}

int CSharpScriptHost::Impl::SetStateBoolCallback(std::int64_t contextHandle,
                                                 const char* key,
                                                 int value) noexcept
{
    try
    {
        auto* impl = LookupContext(contextHandle);
        return impl == nullptr
                   ? 1
                   : static_cast<int>(impl->SetStateBoolFromManaged(contextHandle, key, value));
    }
    catch (...)
    {
        return static_cast<int>(NativeCallbackStatus::OperationFailed);
    }
}

int CSharpScriptHost::Impl::SetStateStringCallback(std::int64_t contextHandle,
                                                   const char* key,
                                                   const char* value) noexcept
{
    try
    {
        auto* impl = LookupContext(contextHandle);
        return impl == nullptr
                   ? 1
                   : static_cast<int>(impl->SetStateStringFromManaged(contextHandle, key, value));
    }
    catch (...)
    {
        return static_cast<int>(NativeCallbackStatus::OperationFailed);
    }
}

int CSharpScriptHost::Impl::StatePortAvailableCallback(std::int64_t contextHandle) noexcept
{
    try
    {
        auto* impl = LookupContext(contextHandle);
        return impl != nullptr && impl->FindInstanceByContext(contextHandle) != nullptr &&
                       impl->options.statePort != nullptr && impl->options.grantStatePortAccess
                   ? 1
                   : 0;
    }
    catch (...)
    {
        return 0;
    }
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::AdmitEntityOperation(
    const std::int64_t contextHandle, const std::int64_t entityHandle,
    const std::string_view capability, const std::string_view operation, InstanceState*& state)
{
    state = FindInstanceByContext(contextHandle);
    if (state == nullptr) return NativeCallbackStatus::InvalidArgument;
    if (!RequireCapability(*state, capability, operation))
        return NativeCallbackStatus::CapabilityDenied;
    if (!RequireWorld(*state, operation)) return NativeCallbackStatus::WorldUnavailable;
    if (entityHandle <= 0)
    {
        RecordInvalidEntityHandle(*state, entityHandle, std::string(operation));
        return NativeCallbackStatus::InvalidEntity;
    }
    return NativeCallbackStatus::Ok;
}

namespace
{
[[nodiscard]] bool AllFinite(const float x, const float y, const float z, const float w) noexcept
{
    return std::isfinite(x) && std::isfinite(y) && std::isfinite(z) && std::isfinite(w);
}

[[nodiscard]] std::string_view VectorOperationName(const int property, const bool write) noexcept
{
    switch (static_cast<EntityVectorProperty>(property))
    {
    case EntityVectorProperty::Rotation: return write ? "Entity.SetRotation" : "Entity.GetRotation";
    case EntityVectorProperty::Scale: return write ? "Entity.SetScale" : "Entity.GetScale";
    case EntityVectorProperty::Color: return write ? "Entity.SetColor" : "Entity.GetColor";
    case EntityVectorProperty::Velocity: return write ? "Physics.SetVelocity" : "Physics.GetVelocity";
    case EntityVectorProperty::AngularVelocity:
        return write ? "Physics.SetAngularVelocity" : "Physics.GetAngularVelocity";
    // Pushes are commands; there is nothing to read back.
    case EntityVectorProperty::Force: return write ? "Physics.AddForce" : "";
    case EntityVectorProperty::Impulse: return write ? "Physics.AddImpulse" : "";
    case EntityVectorProperty::Torque: return write ? "Physics.AddTorque" : "";
    case EntityVectorProperty::LightColor: return write ? "Light.SetColor" : "Light.GetColor";
    case EntityVectorProperty::LightShape: return write ? "Light.SetShape" : "Light.GetShape";
    }
    return {};
}

[[nodiscard]] std::string_view VectorCapability(const int property, const bool write) noexcept
{
    switch (static_cast<EntityVectorProperty>(property))
    {
    case EntityVectorProperty::Color:
    case EntityVectorProperty::LightColor:
    case EntityVectorProperty::LightShape: return kCapabilityAppearance;
    case EntityVectorProperty::Velocity:
    case EntityVectorProperty::AngularVelocity:
    case EntityVectorProperty::Force:
    case EntityVectorProperty::Impulse:
    case EntityVectorProperty::Torque: return kCapabilityPhysics;
    default: return write ? kCapabilityTransformWrite : kCapabilityTransformRead;
    }
}
} // namespace

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::SetEntityVectorFromManaged(
    const std::int64_t contextHandle, const std::int64_t entityHandle, const int property,
    const float x, const float y, const float z, const float w)
{
    const auto operation = VectorOperationName(property, true);
    if (operation.empty() || !AllFinite(x, y, z, w)) return NativeCallbackStatus::InvalidArgument;
    InstanceState* state = nullptr;
    const auto admitted = AdmitEntityOperation(
        contextHandle, entityHandle, VectorCapability(property, true), operation, state);
    if (admitted != NativeCallbackStatus::Ok) return admitted;

    const ScriptEntityHandle entity{static_cast<std::uint64_t>(entityHandle)};
    ScriptHostOperationResult result;
    switch (static_cast<EntityVectorProperty>(property))
    {
    case EntityVectorProperty::Rotation:
    {
        const float length = std::sqrt(x * x + y * y + z * z + w * w);
        if (length < 1.0e-6F) return NativeCallbackStatus::InvalidArgument;
        result = options.world->SetRotation(entity, {x / length, y / length, z / length, w / length});
        break;
    }
    case EntityVectorProperty::Scale:
        result = options.world->SetScale(entity, {x, y, z});
        break;
    case EntityVectorProperty::Color:
        result = options.world->SetColor(entity, {x, y, z, w});
        break;
    case EntityVectorProperty::Velocity:
        result = options.world->SetPhysicsVector(entity, ScriptPhysicsVector::Velocity, {x, y, z});
        break;
    case EntityVectorProperty::AngularVelocity:
        result = options.world->SetPhysicsVector(
            entity, ScriptPhysicsVector::AngularVelocity, {x, y, z});
        break;
    case EntityVectorProperty::Force:
        result = options.world->ApplyForce(entity, ScriptForceMode::Force, {x, y, z});
        break;
    case EntityVectorProperty::Impulse:
        result = options.world->ApplyForce(entity, ScriptForceMode::Impulse, {x, y, z});
        break;
    case EntityVectorProperty::Torque:
        result = options.world->ApplyForce(entity, ScriptForceMode::Torque, {x, y, z});
        break;
    case EntityVectorProperty::LightColor:
    case EntityVectorProperty::LightShape:
    {
        // Each call changes half of the light; read the rest back first.
        auto current = options.world->GetLight(entity);
        if (!current.Succeeded())
        {
            result.diagnostics = std::move(current.diagnostics);
            break;
        }
        auto light = current.light;
        if (static_cast<EntityVectorProperty>(property) == EntityVectorProperty::LightColor)
        {
            light.color = {x, y, z, 1.0F};
            light.intensity = w;
        }
        else
        {
            light.range = x;
            light.innerConeDegrees = y;
            light.outerConeDegrees = z;
        }
        result = options.world->SetLight(entity, light);
        break;
    }
    }
    if (!result.Succeeded())
    {
        RecordWorldDiagnostics(*state, std::move(result.diagnostics));
        return NativeCallbackStatus::InvalidEntity;
    }
    return NativeCallbackStatus::Ok;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::GetEntityVectorFromManaged(
    const std::int64_t contextHandle, const std::int64_t entityHandle, const int property,
    float* values)
{
    const auto operation = VectorOperationName(property, false);
    if (operation.empty() || values == nullptr) return NativeCallbackStatus::InvalidArgument;
    InstanceState* state = nullptr;
    const auto admitted = AdmitEntityOperation(
        contextHandle, entityHandle, VectorCapability(property, false), operation, state);
    if (admitted != NativeCallbackStatus::Ok) return admitted;

    const ScriptEntityHandle entity{static_cast<std::uint64_t>(entityHandle)};
    std::vector<ScriptDiagnostic> diagnostics;
    bool succeeded = false;
    switch (static_cast<EntityVectorProperty>(property))
    {
    case EntityVectorProperty::Rotation:
    {
        auto result = options.world->GetRotation(entity);
        succeeded = result.Succeeded();
        diagnostics = std::move(result.diagnostics);
        values[0] = result.rotation.x;
        values[1] = result.rotation.y;
        values[2] = result.rotation.z;
        values[3] = result.rotation.w;
        break;
    }
    case EntityVectorProperty::Scale:
    {
        auto result = options.world->GetScale(entity);
        succeeded = result.Succeeded();
        diagnostics = std::move(result.diagnostics);
        values[0] = result.value.x;
        values[1] = result.value.y;
        values[2] = result.value.z;
        values[3] = 0.0F;
        break;
    }
    case EntityVectorProperty::Color:
    {
        auto result = options.world->GetColor(entity);
        succeeded = result.Succeeded();
        diagnostics = std::move(result.diagnostics);
        values[0] = result.color.r;
        values[1] = result.color.g;
        values[2] = result.color.b;
        values[3] = result.color.a;
        break;
    }
    case EntityVectorProperty::Velocity:
    case EntityVectorProperty::AngularVelocity:
    {
        auto result = options.world->GetPhysicsVector(entity,
            static_cast<EntityVectorProperty>(property) == EntityVectorProperty::Velocity
                ? ScriptPhysicsVector::Velocity : ScriptPhysicsVector::AngularVelocity);
        succeeded = result.Succeeded();
        diagnostics = std::move(result.diagnostics);
        values[0] = result.value.x;
        values[1] = result.value.y;
        values[2] = result.value.z;
        values[3] = 0.0F;
        break;
    }
    case EntityVectorProperty::LightColor:
    case EntityVectorProperty::LightShape:
    {
        auto result = options.world->GetLight(entity);
        succeeded = result.Succeeded();
        diagnostics = std::move(result.diagnostics);
        const auto& light = result.light;
        const bool color = static_cast<EntityVectorProperty>(property) == EntityVectorProperty::LightColor;
        values[0] = color ? light.color.r : light.range;
        values[1] = color ? light.color.g : light.innerConeDegrees;
        values[2] = color ? light.color.b : light.outerConeDegrees;
        values[3] = color ? light.intensity : 0.0F;
        break;
    }
    case EntityVectorProperty::Force:
    case EntityVectorProperty::Impulse:
    case EntityVectorProperty::Torque: return NativeCallbackStatus::InvalidArgument;
    }
    if (!succeeded)
    {
        RecordWorldDiagnostics(*state, std::move(diagnostics));
        return NativeCallbackStatus::InvalidEntity;
    }
    return NativeCallbackStatus::Ok;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::SetEntityVisibleFromManaged(
    const std::int64_t contextHandle, const std::int64_t entityHandle, const int visible)
{
    InstanceState* state = nullptr;
    const auto admitted = AdmitEntityOperation(
        contextHandle, entityHandle, kCapabilityAppearance, "Entity.SetVisible", state);
    if (admitted != NativeCallbackStatus::Ok) return admitted;
    auto result = options.world->SetVisible(
        {static_cast<std::uint64_t>(entityHandle)}, visible != 0);
    if (!result.Succeeded())
    {
        RecordWorldDiagnostics(*state, std::move(result.diagnostics));
        return NativeCallbackStatus::InvalidEntity;
    }
    return NativeCallbackStatus::Ok;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::GetEntityVisibleFromManaged(
    const std::int64_t contextHandle, const std::int64_t entityHandle, int* visible)
{
    if (visible == nullptr) return NativeCallbackStatus::InvalidArgument;
    InstanceState* state = nullptr;
    const auto admitted = AdmitEntityOperation(
        contextHandle, entityHandle, kCapabilityAppearance, "Entity.GetVisible", state);
    if (admitted != NativeCallbackStatus::Ok) return admitted;
    auto result = options.world->GetVisible({static_cast<std::uint64_t>(entityHandle)});
    if (!result.Succeeded())
    {
        RecordWorldDiagnostics(*state, std::move(result.diagnostics));
        return NativeCallbackStatus::InvalidEntity;
    }
    *visible = result.value ? 1 : 0;
    return NativeCallbackStatus::Ok;
}

NativeCallbackStatus CSharpScriptHost::Impl::GetHierarchyFlagFromManaged(
    std::int64_t contextHandle, std::int64_t entityHandle, bool visibility, int* value)
{
    if (!value) return NativeCallbackStatus::InvalidArgument;
    *value = 0;
    InstanceState* state = nullptr;
    const auto admitted = AdmitEntityOperation(contextHandle, entityHandle,
        visibility ? kCapabilityAppearance : kCapabilityEntityActive,
        visibility ? "Entity.GetVisibleInHierarchy" : "Entity.GetActiveInHierarchy", state);
    if (admitted != NativeCallbackStatus::Ok) return admitted;
    const ScriptEntityHandle entity{static_cast<std::uint64_t>(entityHandle)};
    auto result = visibility ? options.world->GetVisibleInHierarchy(entity)
                             : options.world->GetActiveInHierarchy(entity);
    if (!result.Succeeded())
    {
        RecordWorldDiagnostics(*state, std::move(result.diagnostics));
        return NativeCallbackStatus::InvalidEntity;
    }
    *value = result.value ? 1 : 0;
    return NativeCallbackStatus::Ok;
}

[[nodiscard]] NativeCallbackStatus CSharpScriptHost::Impl::DestroyEntityFromManaged(
    const std::int64_t contextHandle, const std::int64_t entityHandle)
{
    InstanceState* state = nullptr;
    const auto admitted = AdmitEntityOperation(
        contextHandle, entityHandle, kCapabilityDestroyEntity, "World.DestroyEntity", state);
    if (admitted != NativeCallbackStatus::Ok) return admitted;
    auto result = options.world->DestroyEntity({static_cast<std::uint64_t>(entityHandle)});
    if (!result.Succeeded())
    {
        RecordWorldDiagnostics(*state, std::move(result.diagnostics));
        return NativeCallbackStatus::InvalidEntity;
    }
    return NativeCallbackStatus::Ok;
}

#define SAGA_CALLBACK_BODY(expression)                                                \
    try                                                                               \
    {                                                                                 \
        auto* impl = LookupContext(contextHandle);                                    \
        return impl == nullptr                                                        \
            ? static_cast<int>(NativeCallbackStatus::InvalidArgument)                 \
            : static_cast<int>(expression);                                           \
    }                                                                                 \
    catch (...)                                                                       \
    {                                                                                 \
        return static_cast<int>(NativeCallbackStatus::OperationFailed);               \
    }

int CSharpScriptHost::Impl::GetConfigurationInt32Callback(
    const std::int64_t contextHandle, const char* key, std::int32_t* value) noexcept
{
    SAGA_CALLBACK_BODY(impl->GetConfigurationInt32FromManaged(contextHandle, key, value))
}

int CSharpScriptHost::Impl::GetConfigurationDoubleCallback(
    const std::int64_t contextHandle, const char* key, double* value) noexcept
{
    SAGA_CALLBACK_BODY(impl->GetConfigurationDoubleFromManaged(contextHandle, key, value))
}

int CSharpScriptHost::Impl::GetConfigurationStringCallback(
    const std::int64_t contextHandle, const char* key, char* value, const int length) noexcept
{
    SAGA_CALLBACK_BODY(
        impl->GetConfigurationStringFromManaged(contextHandle, key, value, length))
}

int CSharpScriptHost::Impl::QueryInputCallback(
    const std::int64_t contextHandle, const char* actionId,
    const int state, int* value) noexcept
{
    SAGA_CALLBACK_BODY(impl->QueryInputFromManaged(contextHandle, actionId, state, value))
}

int CSharpScriptHost::Impl::InputProfileCallback(
    std::int64_t contextHandle, int op, const char* action, const char* device, const char* original,
    const char* value, char* text, int capacity, int* status) noexcept
{
    SAGA_CALLBACK_BODY(impl->InputProfileFromManaged(contextHandle, op, action, device, original,
        value, text, capacity, status))
}

int CSharpScriptHost::Impl::GetInputVectorCallback(
    const std::int64_t contextHandle, const char* actionId, float* value) noexcept
{
    SAGA_CALLBACK_BODY(impl->GetInputVectorFromManaged(contextHandle, actionId, value))
}

int CSharpScriptHost::Impl::GetInputValueCallback(
    const std::int64_t contextHandle, const char* actionId, double* value) noexcept
{
    SAGA_CALLBACK_BODY(impl->GetInputValueFromManaged(contextHandle, actionId, value))
}

int CSharpScriptHost::Impl::FindEntityCallback(
    const std::int64_t contextHandle, const char* stableId,
    std::int64_t* entityHandle) noexcept
{
    SAGA_CALLBACK_BODY(impl->FindEntityFromManaged(contextHandle, stableId, entityHandle))
}

int CSharpScriptHost::Impl::SetEntityActiveCallback(
    const std::int64_t contextHandle, const std::int64_t entityHandle,
    const int active) noexcept
{
    SAGA_CALLBACK_BODY(
        impl->SetEntityActiveFromManaged(contextHandle, entityHandle, active))
}

int CSharpScriptHost::Impl::GetEntityActiveCallback(
    const std::int64_t contextHandle, const std::int64_t entityHandle,
    int* active) noexcept
{
    SAGA_CALLBACK_BODY(
        impl->GetEntityActiveFromManaged(contextHandle, entityHandle, active))
}

int CSharpScriptHost::Impl::GetStateInt32Callback(
    const std::int64_t contextHandle, const char* key, std::int32_t* value) noexcept
{
    SAGA_CALLBACK_BODY(impl->GetStateInt32FromManaged(contextHandle, key, value))
}

int CSharpScriptHost::Impl::GetStateDoubleCallback(
    const std::int64_t contextHandle, const char* key, double* value) noexcept
{
    SAGA_CALLBACK_BODY(impl->GetStateDoubleFromManaged(contextHandle, key, value))
}

int CSharpScriptHost::Impl::GetStateStringCallback(
    const std::int64_t contextHandle, const char* key, char* value,
    const int length) noexcept
{
    SAGA_CALLBACK_BODY(impl->GetStateStringFromManaged(contextHandle, key, value, length))
}

int CSharpScriptHost::Impl::SetStateInt32Callback(
    const std::int64_t contextHandle, const char* key, const std::int32_t value) noexcept
{
    SAGA_CALLBACK_BODY(impl->SetStateInt32FromManaged(contextHandle, key, value))
}

int CSharpScriptHost::Impl::SetStateDoubleCallback(
    const std::int64_t contextHandle, const char* key, const double value) noexcept
{
    SAGA_CALLBACK_BODY(impl->SetStateDoubleFromManaged(contextHandle, key, value))
}

int CSharpScriptHost::Impl::RequestExitCallback(
    const std::int64_t contextHandle) noexcept
{
    SAGA_CALLBACK_BODY(impl->RequestExitFromManaged(contextHandle))
}

int CSharpScriptHost::Impl::LoadSceneCallback(
    const std::int64_t contextHandle, const char* scene) noexcept
{
    SAGA_CALLBACK_BODY(impl->LoadSceneFromManaged(contextHandle, scene))
}

int CSharpScriptHost::Impl::SoundCallback(const std::int64_t contextHandle, const char* event,
    const int operation, const std::int64_t entityHandle, const int play, int* result) noexcept
{
    SAGA_CALLBACK_BODY(impl->SoundFromManaged(contextHandle, event, operation, entityHandle, play, result))
}

int CSharpScriptHost::Impl::ClickedCallback(const std::int64_t contextHandle,
    std::int64_t* entity) noexcept
{
    SAGA_CALLBACK_BODY(impl->ClickedFromManaged(contextHandle, entity))
}

int CSharpScriptHost::Impl::AnimationCallback(const std::int64_t contextHandle,
    const std::int64_t entityHandle, const int operation, const char* name, const double speed,
    int* result) noexcept
{
    SAGA_CALLBACK_BODY(impl->AnimationFromManaged(contextHandle, entityHandle, operation, name, speed, result))
}

int CSharpScriptHost::Impl::SetEntityVectorCallback(const std::int64_t contextHandle,
                                                    const std::int64_t entityHandle,
                                                    const int property, const float x,
                                                    const float y, const float z,
                                                    const float w) noexcept
{
    SAGA_CALLBACK_BODY(
        impl->SetEntityVectorFromManaged(contextHandle, entityHandle, property, x, y, z, w))
}

int CSharpScriptHost::Impl::GetEntityVectorCallback(const std::int64_t contextHandle,
                                                    const std::int64_t entityHandle,
                                                    const int property, float* values) noexcept
{
    SAGA_CALLBACK_BODY(
        impl->GetEntityVectorFromManaged(contextHandle, entityHandle, property, values))
}

int CSharpScriptHost::Impl::SetEntityVisibleCallback(const std::int64_t contextHandle,
                                                     const std::int64_t entityHandle,
                                                     const int visible) noexcept
{
    SAGA_CALLBACK_BODY(impl->SetEntityVisibleFromManaged(contextHandle, entityHandle, visible))
}

int CSharpScriptHost::Impl::GetEntityVisibleCallback(const std::int64_t contextHandle,
                                                     const std::int64_t entityHandle,
                                                     int* visible) noexcept
{
    SAGA_CALLBACK_BODY(impl->GetEntityVisibleFromManaged(contextHandle, entityHandle, visible))
}

int CSharpScriptHost::Impl::GetActiveInHierarchyCallback(
    std::int64_t contextHandle, std::int64_t entityHandle, int* value) noexcept
{
    SAGA_CALLBACK_BODY(impl->GetHierarchyFlagFromManaged(contextHandle, entityHandle, false, value))
}

int CSharpScriptHost::Impl::GetVisibleInHierarchyCallback(
    std::int64_t contextHandle, std::int64_t entityHandle, int* value) noexcept
{
    SAGA_CALLBACK_BODY(impl->GetHierarchyFlagFromManaged(contextHandle, entityHandle, true, value))
}

int CSharpScriptHost::Impl::DestroyEntityCallback(const std::int64_t contextHandle,
                                                  const std::int64_t entityHandle) noexcept
{
    SAGA_CALLBACK_BODY(impl->DestroyEntityFromManaged(contextHandle, entityHandle))
}

int CSharpScriptHost::Impl::MatchesEntityCallback(
    std::int64_t contextHandle, std::int64_t entity, int mask) noexcept
{
    SAGA_CALLBACK_BODY(impl->MatchesEntityFromManaged(contextHandle, entity, mask))
}

int CSharpScriptHost::Impl::GetParentCallback(
    std::int64_t contextHandle, std::int64_t entity, std::int64_t* parent) noexcept
{
    SAGA_CALLBACK_BODY(impl->GetParentFromManaged(contextHandle, entity, parent))
}

int CSharpScriptHost::Impl::GetWorldPositionCallback(
    std::int64_t contextHandle, std::int64_t entity, float* x, float* y, float* z) noexcept
{
    SAGA_CALLBACK_BODY(impl->GetPositionFromManaged(contextHandle, entity, x, y, z, true))
}

int CSharpScriptHost::Impl::QueryEntitiesCallback(std::int64_t contextHandle,
    const char* classId, int mask, std::int64_t root, int flags,
    std::int64_t* entities, int capacity, int* total) noexcept
{
    SAGA_CALLBACK_BODY(impl->QueryEntitiesFromManaged(contextHandle, classId, mask, root, flags,
                                                      entities, capacity, total))
}

int CSharpScriptHost::Impl::GetTouchingCallback(const std::int64_t contextHandle,
                                                const std::int64_t entityHandle,
                                                std::int64_t* entities,
                                                const int capacity,
                                                int* total) noexcept
{
    SAGA_CALLBACK_BODY(
        impl->GetTouchingFromManaged(contextHandle, entityHandle, entities, capacity, total))
}

int CSharpScriptHost::Impl::CloneEntityCallback(const std::int64_t contextHandle,
                                                const std::int64_t sourceHandle,
                                                std::int64_t* copyHandle) noexcept
{
    SAGA_CALLBACK_BODY(impl->CloneEntityFromManaged(contextHandle, sourceHandle, copyHandle))
}

int CSharpScriptHost::Impl::RequestUseCallback(const std::int64_t contextHandle,
                                              const std::int64_t entityHandle) noexcept
{
    SAGA_CALLBACK_BODY(impl->RequestUseFromManaged(contextHandle, entityHandle))
}

int CSharpScriptHost::Impl::MoveCharacterCallback(const std::int64_t contextHandle,
                                                 const std::int64_t entityHandle,
                                                 const float x, const float y, const float z,
                                                 float* values, int* flags) noexcept
{
    SAGA_CALLBACK_BODY(
        impl->MoveCharacterFromManaged(contextHandle, entityHandle, x, y, z, values, flags))
}

int CSharpScriptHost::Impl::EntityExistsCallback(const std::int64_t contextHandle,
                                                 const std::int64_t entityHandle,
                                                 int* exists) noexcept
{
    SAGA_CALLBACK_BODY(impl->EntityExistsFromManaged(contextHandle, entityHandle, exists))
}

int CSharpScriptHost::Impl::GetEntityPositionsCallback(const std::int64_t contextHandle,
                                                       const std::int64_t* entities,
                                                       const int count,
                                                       float* positions) noexcept
{
    SAGA_CALLBACK_BODY(
        impl->GetEntityPositionsFromManaged(contextHandle, entities, count, positions))
}

int CSharpScriptHost::Impl::SetEntityPositionsCallback(const std::int64_t contextHandle,
                                                       const std::int64_t* entities,
                                                       const int count,
                                                       const float* positions) noexcept
{
    SAGA_CALLBACK_BODY(
        impl->SetEntityPositionsFromManaged(contextHandle, entities, count, positions))
}

int CSharpScriptHost::Impl::RaycastCallback(const std::int64_t contextHandle, const float* ray,
                                            const float maxDistance,
                                            const std::int64_t ignoreEntity,
                                            std::int64_t* hitEntity, float* hitValues) noexcept
{
    SAGA_CALLBACK_BODY(impl->RaycastFromManaged(
        contextHandle, ray, maxDistance, ignoreEntity, hitEntity, hitValues))
}

#undef SAGA_CALLBACK_BODY

} // namespace SagaEngine::Scripting
