// SPDX-License-Identifier: MPL-2.0
/// @file CSharpScriptHostGraphics.cpp
/// @brief The Graphics package's engine call: one request at a time, handed
///        to the runtime that draws.

#include "CSharpScriptHostImpl.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace SagaEngine::Scripting
{

NativeCallbackStatus CSharpScriptHost::Impl::GraphicsFromManaged(const std::int64_t contextHandle,
    const std::int64_t entityHandle, const int operation, const int volume, const float* numbers,
    const float* values, const float* weights, const int count, float* result)
{
    auto* state = FindInstanceByContext(contextHandle);
    const bool look = count != 0;
    if (state == nullptr || numbers == nullptr || result == nullptr || entityHandle < 0 || volume < 0 ||
        operation < static_cast<int>(ScriptGraphicsOperation::Apply) ||
        operation > static_cast<int>(ScriptGraphicsOperation::LampShadows) ||
        (look && (count != static_cast<int>(kScriptLookSettings) || values == nullptr || weights == nullptr)))
        return NativeCallbackStatus::InvalidArgument;
    ScriptGraphicsRequest request;
    request.operation = static_cast<ScriptGraphicsOperation>(operation);
    request.volume = volume;
    if (look)
    {
        request.values = {values, kScriptLookSettings};
        request.weights = {weights, kScriptLookSettings};
    }
    const auto finite = [](const float value) { return std::isfinite(value); };
    std::copy_n(numbers, request.numbers.size(), request.numbers.begin());
    std::fill_n(result, 4, 0.0F);
    if (!std::all_of(request.numbers.begin(), request.numbers.end(), finite) ||
        !std::all_of(request.values.begin(), request.values.end(), finite) ||
        !std::all_of(request.weights.begin(), request.weights.end(), finite))
        return NativeCallbackStatus::InvalidArgument;
    if (!RequireCapability(*state, kCapabilityGraphics, "Graphics")) return NativeCallbackStatus::CapabilityDenied;
    request.entity = ScriptEntityHandle{static_cast<std::uint64_t>(entityHandle)};
    if (request.entity.IsValid())
    {
        if (!RequireWorld(*state, "Graphics")) return NativeCallbackStatus::WorldUnavailable;
        if (!options.world->Exists(request.entity)) return NativeCallbackStatus::InvalidEntity;
    }
    if (options.graphicsPort == nullptr) return NativeCallbackStatus::Ok;
    std::array<float, 4> answer{};
    if (!options.graphicsPort->Command(request, answer)) return NativeCallbackStatus::InvalidArgument;
    std::copy(answer.begin(), answer.end(), result);
    return NativeCallbackStatus::Ok;
}

int CSharpScriptHost::Impl::GraphicsCallback(const std::int64_t contextHandle, const std::int64_t entity,
    const int operation, const int volume, const float* numbers, const float* values, const float* weights,
    const int count, float* result) noexcept
{
    try
    {
        auto* impl = LookupContext(contextHandle);
        return static_cast<int>(impl == nullptr ? NativeCallbackStatus::InvalidArgument
            : impl->GraphicsFromManaged(contextHandle, entity, operation, volume, numbers, values, weights,
                  count, result));
    }
    catch (...)
    {
        return static_cast<int>(NativeCallbackStatus::OperationFailed);
    }
}

} // namespace SagaEngine::Scripting
