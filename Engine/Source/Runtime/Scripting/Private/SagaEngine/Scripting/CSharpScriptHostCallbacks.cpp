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

int CSharpScriptHost::Impl::ClockCallback(const std::int64_t contextHandle,
    const int operation, const double value, double* result) noexcept
{
    SAGA_CALLBACK_BODY(impl->ClockFromManaged(contextHandle, operation, value, result))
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

int CSharpScriptHost::Impl::CloneBatchCallback(const std::int64_t contextHandle, const std::int64_t source,
    const int count, const int visual, std::int64_t* first, int* width) noexcept
{
    SAGA_CALLBACK_BODY(impl->CloneBatchFromManaged(contextHandle, source, count, visual, first, width))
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
