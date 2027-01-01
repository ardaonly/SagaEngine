// SPDX-License-Identifier: MPL-2.0
/// @file CSharpScriptHostSubscene.cpp
/// @brief The Subscene package's engine call: open, close and time the scenes
///        that play inside the running one.

#include "CSharpScriptHostImpl.hpp"

#include <cmath>

namespace SagaEngine::Scripting
{

NativeCallbackStatus CSharpScriptHost::Impl::SubsceneFromManaged(const std::int64_t contextHandle,
    const int operation, const std::int64_t id, const char* scene, const double value, double* result)
{
    if (result == nullptr || scene == nullptr || id < 0 || !std::isfinite(value) ||
        operation < static_cast<int>(ScriptSubsceneOperation::Inside) ||
        operation > static_cast<int>(ScriptSubsceneOperation::SetSpeed))
        return NativeCallbackStatus::InvalidArgument;
    const auto asked = static_cast<ScriptSubsceneOperation>(operation);
    *result = 0.0;
    // Every game asks this once, while its first behavior is still being made
    // and before the host knows it. It gives nothing away, so it needs no grant.
    if (asked != ScriptSubsceneOperation::Inside)
    {
        auto* state = FindInstanceByContext(contextHandle);
        if (state == nullptr) return NativeCallbackStatus::InvalidArgument;
        if (!RequireCapability(*state, kCapabilitySubscene, "Subscene"))
            return NativeCallbackStatus::CapabilityDenied;
    }
    if (options.subscenePort == nullptr)
        return asked == ScriptSubsceneOperation::Inside ? NativeCallbackStatus::Ok
                                                        : NativeCallbackStatus::OperationFailed;
    return options.subscenePort->Command(asked, id, scene, value, *result)
        ? NativeCallbackStatus::Ok : NativeCallbackStatus::OperationFailed;
}

int CSharpScriptHost::Impl::SubsceneCallback(const std::int64_t contextHandle, const int operation,
    const std::int64_t id, const char* scene, const double value, double* result) noexcept
{
    try
    {
        auto* impl = LookupContext(contextHandle);
        return static_cast<int>(impl == nullptr ? NativeCallbackStatus::InvalidArgument
            : impl->SubsceneFromManaged(contextHandle, operation, id, scene, value, result));
    }
    catch (...)
    {
        return static_cast<int>(NativeCallbackStatus::OperationFailed);
    }
}

} // namespace SagaEngine::Scripting
