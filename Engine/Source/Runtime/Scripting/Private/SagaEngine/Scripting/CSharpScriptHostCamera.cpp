// SPDX-License-Identifier: MPL-2.0
/// @file CSharpScriptHostCamera.cpp
/// @brief The Camera package's engine call: one request at a time, handed to
///        the runtime's camera port.

#include "CSharpScriptHostImpl.hpp"

#include <array>
#include <cmath>

namespace SagaEngine::Scripting
{

NativeCallbackStatus CSharpScriptHost::Impl::CameraFromManaged(const std::int64_t contextHandle,
    const std::int64_t entityHandle, const int operation, const float* values, float* result)
{
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr || values == nullptr || result == nullptr || entityHandle < 0 ||
        operation < static_cast<int>(ScriptCameraOperation::Follow) ||
        operation > static_cast<int>(ScriptCameraOperation::Keep))
        return NativeCallbackStatus::InvalidArgument;
    std::array<float, 4> request{};
    for (std::size_t index = 0; index < request.size(); ++index)
    {
        if (!std::isfinite(values[index])) return NativeCallbackStatus::InvalidArgument;
        request[index] = values[index];
        result[index] = 0.0F;
    }
    result[3] = 1.0F;
    if (!RequireCapability(*state, kCapabilityCamera, "Camera")) return NativeCallbackStatus::CapabilityDenied;
    if (!RequireWorld(*state, "Camera")) return NativeCallbackStatus::WorldUnavailable;
    const auto kind = static_cast<ScriptCameraOperation>(operation);
    const ScriptEntityHandle entity{static_cast<std::uint64_t>(entityHandle)};
    const bool named = kind == ScriptCameraOperation::Follow || kind == ScriptCameraOperation::ThirdPerson ||
        kind == ScriptCameraOperation::FirstPerson || kind == ScriptCameraOperation::LookAt ||
        kind == ScriptCameraOperation::Keep;
    if (named && (!entity.IsValid() || !options.world->Exists(entity))) return NativeCallbackStatus::InvalidEntity;
    if (options.cameraPort == nullptr) return NativeCallbackStatus::Ok;
    std::array<float, 4> answer{};
    if (!options.cameraPort->Command(kind, entity, request, answer)) return NativeCallbackStatus::InvalidArgument;
    for (std::size_t index = 0; index < answer.size(); ++index) result[index] = answer[index];
    return NativeCallbackStatus::Ok;
}

int CSharpScriptHost::Impl::CameraCallback(const std::int64_t contextHandle, const std::int64_t entity,
    const int operation, const float* values, float* result) noexcept
{
    try
    {
        auto* impl = LookupContext(contextHandle);
        return static_cast<int>(impl == nullptr ? NativeCallbackStatus::InvalidArgument
            : impl->CameraFromManaged(contextHandle, entity, operation, values, result));
    }
    catch (...)
    {
        return static_cast<int>(NativeCallbackStatus::OperationFailed);
    }
}

} // namespace SagaEngine::Scripting
