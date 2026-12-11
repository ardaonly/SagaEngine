// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Audio/IAudioBackend.h"

#include <memory>
#include <span>
#include <string>

namespace SagaEngine::Audio
{
// Private implementation. miniaudio types stay out of installed headers.
class MiniaudioPlayback final : public IAudioBackend
{
public:
    explicit MiniaudioPlayback(bool offline);
    ~MiniaudioPlayback() override;
    bool Initialize() override;
    void Shutdown() override;
    void RenderAudio() override;
    bool LoadBank(const char*) override;
    void UnloadBank(const char*) override;
    AudioPlayId PostEvent(const char*, AudioObjectId) override;
    void StopEvent(AudioPlayId) override;
    void StopAll(AudioObjectId) override;
    void RegisterGameObject(AudioObjectId) override;
    void UnregisterGameObject(AudioObjectId) override;
    void SetObjectTransform(AudioObjectId, const AudioTransform&) override;
    void SetListenerTransform(const AudioTransform&) override;
    void SetRTPC(AudioObjectId, const char*, float) override;
    void SetSwitch(AudioObjectId, const char*, const char*) override;
    void SetState(const char*, const char*) override;
    bool RenderOffline(std::span<float> stereo);
    bool IsPlaying(AudioPlayId);
    bool FadeOut(AudioPlayId, std::uint32_t milliseconds);
    std::string OutputName() const;
    std::string LastError() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m;
};
} // namespace SagaEngine::Audio
