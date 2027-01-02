// SPDX-License-Identifier: MPL-2.0
/// @file CSharpScriptHostAudio.cpp
/// @brief The Audio package's engine call: one request at a time, handed to
///        the runtime's sound port.

#include "CSharpScriptHostImpl.hpp"

#include <array>
#include <cmath>

namespace SagaEngine::Scripting
{

NativeCallbackStatus CSharpScriptHost::Impl::MixFromManaged(const std::int64_t contextHandle,
    const std::int64_t entityHandle, const int operation, const int play, const char* event,
    const float* values, double* result)
{
    auto* state = FindInstanceByContext(contextHandle);
    if (state == nullptr || event == nullptr || values == nullptr || result == nullptr ||
        entityHandle < 0 || play < 0 || operation < static_cast<int>(ScriptMixOperation::PlayMusic) ||
        operation > static_cast<int>(ScriptMixOperation::MicClear))
        return NativeCallbackStatus::InvalidArgument;
    *result = 0.0;
    std::array<float, 8> request{};
    for (std::size_t index = 0; index < request.size(); ++index)
    {
        if (!std::isfinite(values[index])) return NativeCallbackStatus::InvalidArgument;
        request[index] = values[index];
    }
    const bool microphone = operation >= static_cast<int>(ScriptMixOperation::MicEnable);
    if (!RequireCapability(*state, microphone ? "World.Audio.Microphone" : kCapabilityMix,
                           microphone ? "Microphone" : "Audio")) return NativeCallbackStatus::CapabilityDenied;
    const ScriptEntityHandle entity{static_cast<std::uint64_t>(entityHandle)};
    if (entity.IsValid())
    {
        if (!RequireWorld(*state, "Audio.Play")) return NativeCallbackStatus::WorldUnavailable;
        if (!options.world->Exists(entity)) return NativeCallbackStatus::InvalidEntity;
    }
    // A game without sound plays nothing, quietly, like one without a speaker.
    if (options.soundPort == nullptr)
    {
        if (operation == static_cast<int>(ScriptMixOperation::MicUnavailable)) *result = 1.0;
        return NativeCallbackStatus::Ok;
    }
    return options.soundPort->Mix(static_cast<ScriptMixOperation>(operation), entity,
               static_cast<std::uint32_t>(play), event, request, *result)
        ? NativeCallbackStatus::Ok : NativeCallbackStatus::InvalidArgument;
}

int CSharpScriptHost::Impl::MixCallback(const std::int64_t contextHandle, const std::int64_t entity,
    const int operation, const int play, const char* event, const float* values, double* result) noexcept
{
    try
    {
        auto* impl = LookupContext(contextHandle);
        return static_cast<int>(impl == nullptr ? NativeCallbackStatus::InvalidArgument
            : impl->MixFromManaged(contextHandle, entity, operation, play, event, values, result));
    }
    catch (...)
    {
        return static_cast<int>(NativeCallbackStatus::OperationFailed);
    }
}

} // namespace SagaEngine::Scripting
