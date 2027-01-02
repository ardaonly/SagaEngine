// SPDX-License-Identifier: MPL-2.0
/// @file AudioEngine.h
/// @brief Top-level audio engine — orchestrates the full pipeline each frame.
///
/// Pipeline per frame:
///   1. Gameplay pushes GameplayAudioIntents.
///   2. AudioEventMapper produces AudioEvents (context enrichment).
///   3. AudioFilter culls / deduplicates / prioritises.
///   4. AudioQueue bridges to the audio thread.
///   5. Audio thread drains queue → IAudioBackend (Wwise).
///
/// The server sends ONLY intents — never "play sound X".

#pragma once

#include "SagaEngine/Audio/AudioTypes.h"
#include "SagaEngine/Audio/AudioGeometry.h"
#include <mutex>
#include <unordered_map>
#include "SagaEngine/Audio/AudioEvent.h"
#include "SagaEngine/Audio/AudioEventMapper.h"
#include "SagaEngine/Audio/AudioFilter.h"
#include "SagaEngine/Audio/AudioQueue.h"
#include "SagaEngine/Audio/IAudioBackend.h"

#include <memory>
#include <span>
#include <vector>

namespace SagaEngine::Audio
{

class MiniaudioPlayback;

/// Configuration for the audio engine.
struct AudioEngineConfig
{
    AudioFilterConfig filterConfig{};
    bool              useNullBackend = false;   ///< true = silent (headless / tests).
    std::size_t queueCapacity = AudioQueue::DefaultCapacity;
    bool offlineOutput = false; ///< Caller pulls stereo float PCM at 48000 Hz.
    PlaybackConfig playback{};
};

class AudioEngine
{
public:
    AudioEngine() = default;
    ~AudioEngine();

    // ── Lifecycle ────────────────────────────────────────────────

    [[nodiscard]] bool Initialize(const AudioEngineConfig& cfg = {});
    void               Shutdown();

    // Control calls must be serialized with Initialize/Shutdown.
    // Bank and event names are UTF-8. A play ID addresses one instance.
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
    bool LoadBank(const char* path);
    void UnloadBank(const char* path);
    [[nodiscard]] AudioPlayId Play(const char* event, AudioObjectId object = AudioObjectId::kInvalid);
    /// Plays with changes to the event. Invalid for custom/silent backends.
    [[nodiscard]] AudioPlayId Play(const char* event, AudioObjectId object, const PlaybackOptions& options);
    /// Copies mono 48 kHz PCM into a budgeted, one-shot voice. A positive
    /// range places it on a registered object, like a spatial bank event.
    [[nodiscard]] AudioPlayId PlayVoice(std::span<const float> samples, AudioObjectId object,
                                      float pitch, float range);
    void Stop(AudioPlayId id);
    // Live changes to one playback, on top of the event's own gain and pitch.
    bool SetGain(AudioPlayId id, float gain, std::uint32_t milliseconds = 0);
    bool SetPitch(AudioPlayId id, float pitch);
    // A level of its own besides the named bus volumes, reached without a click.
    bool FadeBus(AudioBus bus, float gain, std::uint32_t milliseconds);
    /// Pauses what plays now, except the UI bus. Later sounds play as usual.
    void PauseAll();
    /// Goes on with what PauseAll paused, and with nothing else.
    void ResumeAll();
    // Native playback controls; return false for custom/silent backends.
    bool FadeOut(AudioPlayId id, std::uint32_t milliseconds);
    [[nodiscard]] bool IsPlaying(AudioPlayId id) const;
    bool RenderOffline(std::span<float> interleavedStereo);
    [[nodiscard]] std::string OutputName() const;
    [[nodiscard]] std::string LastPlaybackError() const;

    /// Attach a custom backend before Initialize. Ignored during playback.
    void SetBackend(std::unique_ptr<IAudioBackend> backend);

    // ── Per-frame ────────────────────────────────────────────────

    /// Update listener position + environment (call from gameplay thread).
    void SetListenerContext(const ListenerContext& ctx);

    /// Submit a gameplay intent — will be mapped + filtered this frame.
    void PostIntent(const GameplayAudioIntent& intent);

    /// Process the frame: map → filter → enqueue → dispatch.
    /// Call once per frame from the gameplay thread.
    void Update(float dt);

    /// Dispatch queued events to the backend.
    /// If running single-threaded, call right after Update().
    /// If multi-threaded, call from the audio thread.
    void DispatchToBackend();

    // ── Game object helpers ──────────────────────────────────────

    void RegisterObject(AudioObjectId id);
    void UnregisterObject(AudioObjectId id);
    void SetObjectTransform(AudioObjectId id, const AudioTransform& t);

    // Shape owners use the supplied pose until SetObjectTransform moves them.
    // A single projection drives intent filtering and every attached spatial voice.
    [[nodiscard]] bool SetEmitterShape(AudioObjectId owner, AudioShape shape, const AudioTransform& pose = {});
    bool ClearEmitterShape(AudioObjectId owner);
    [[nodiscard]] std::optional<EmitterSample> GetEmitterSample(AudioObjectId owner) const;

    // ── State / Switch shortcuts ─────────────────────────────────

    void SetEnvironment(EnvironmentType env);
    void SetSwitch(AudioObjectId owner, const char* group, const char* value);
    void SetObjectRTPC(AudioObjectId owner, const char* param, float value);
    void ClearObjectRTPC(AudioObjectId owner, const char* param);
    [[nodiscard]] bool GetVoiceInfo(AudioPlayId id, VoiceInfo& info) const;
    void SetGlobalRTPC(const char* param, float value);

    // ── Diagnostics ──────────────────────────────────────────────

    [[nodiscard]] const AudioFilterStats& GetFilterStats() const noexcept;
    [[nodiscard]] std::size_t             QueueDepth()     const noexcept;
    [[nodiscard]] std::uint64_t DroppedQueueEvents() const noexcept { return m_queue.DroppedEvents(); }
    [[nodiscard]] IAudioBackend*          GetBackend()     const noexcept { return m_backend.get(); }

    // ── Mapper access (for registering custom rules) ─────────────

    [[nodiscard]] AudioEventMapper&       GetMapper() noexcept { return m_mapper; }

private:
    friend class AudioCrowd;
    std::unique_ptr<IAudioBackend> m_backend;
    MiniaudioPlayback* m_native = nullptr; // Owned by m_backend.
    bool m_customBackend = false;
    AudioEventMapper               m_mapper;
    AudioFilter                    m_filter;
    AudioQueue                     m_queue;
    ListenerContext                m_listenerCtx{};

    std::vector<GameplayAudioIntent> m_pendingIntents;
    AudioEventBatch                  m_frameBatch;

    struct Binding
    {
        AudioShape shape;
        AudioTransform pose;
        EmitterSample sample;
    };
    void SendProjection(AudioObjectId owner, const Binding& binding);
    mutable std::mutex m_shapeMutex;
    std::unordered_map<AudioObjectId, Binding> m_shapes;
    bool m_initialized = false;
};

} // namespace SagaEngine::Audio
