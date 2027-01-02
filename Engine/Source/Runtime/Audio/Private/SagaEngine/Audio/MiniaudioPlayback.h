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
    explicit MiniaudioPlayback(bool offline, PlaybackConfig);
    ~MiniaudioPlayback() override;
    bool Initialize() override;
    void Shutdown() override;
    void RenderAudio() override;
    // One outstanding bank request per engine. PollBank, dispatch or render
    // publishes a validated bank. Old voices keep their original clip data.
    bool LoadBankAsync(const char* path);
    BankStatus PollBank();
    bool Pause(AudioPlayId id);
    bool Resume(AudioPlayId id);
    PlaybackState State(AudioPlayId id) const;
    PlaybackStats Stats() const;
    // Absolute 48 kHz mix clock. Scheduled voices reserve capacity.
    std::uint64_t ClockFrames() const;
    AudioPlayId PlayAt(const char* event, std::uint64_t frame, AudioObjectId object = AudioObjectId::kInvalid);
    AudioPlayId PlayVoice(std::span<const float>, AudioObjectId, float pitch, float range);
    // Per-instance placement has no game-object registration or shared transform.
    struct Placement
    {
        Math::Vec3 position;
        float gain;
        std::uint64_t phase;
    };
    AudioPlayId Submit(const char*, AudioObjectId, std::uint64_t, int priority,
                       const Placement* placement = nullptr, const PlaybackOptions* options = nullptr);
    bool SetGain(AudioPlayId, float gain, std::uint32_t milliseconds);
    bool SetPitch(AudioPlayId, float pitch);
    bool FadeBus(AudioBus, float gain, std::uint32_t milliseconds);
    void PauseAll();
    void ResumeAll();
    bool MoveInstance(AudioPlayId id, Math::Vec3 position, float gain);
    bool LoadBank(const char*) override;
    void UnloadBank(const char*) override;
    AudioPlayId PostEvent(const char*, AudioObjectId) override;
    void StopEvent(AudioPlayId) override;
    void StopAll(AudioObjectId) override;
    void RegisterGameObject(AudioObjectId) override;
    void UnregisterGameObject(AudioObjectId) override;
    void SetObjectTransform(AudioObjectId, const AudioTransform&) override;
    void SetListenerTransform(const AudioTransform&) override;
    bool GetVoiceInfo(AudioPlayId, VoiceInfo&) const;
    void ClearObjectRTPC(AudioObjectId, const char*);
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
