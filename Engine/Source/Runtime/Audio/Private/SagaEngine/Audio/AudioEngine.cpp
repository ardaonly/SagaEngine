// SPDX-License-Identifier: MPL-2.0
/// @file AudioEngine.cpp
/// @brief Top-level audio engine — full pipeline: intent → map → filter → dispatch.

#include "SagaEngine/Audio/AudioEngine.h"
#include "MiniaudioPlayback.h"

namespace SagaEngine::Audio
{

AudioEngine::~AudioEngine()
{
    if (m_initialized)
        Shutdown();
}

// ── Lifecycle ────────────────────────────────────────────────────────

bool AudioEngine::Initialize(const AudioEngineConfig& cfg)
{
    if (m_initialized) return true;

    m_filter.SetConfig(cfg.filterConfig);

    if (!m_customBackend)
    {
        m_native = nullptr;
        if (cfg.useNullBackend)
            m_backend = std::make_unique<NullAudioBackend>();
        else
        {
            auto native = std::make_unique<MiniaudioPlayback>(cfg.offlineOutput, cfg.playback);
            m_native = native.get();
            m_backend = std::move(native);
        }
    }
    if (!m_backend->Initialize()) return false;
    m_backend->SetListenerTransform(m_listenerCtx.listenerTransform);
    if (m_native) m_native->SetRTPC(AudioObjectId::kInvalid, "MasterVolume", m_listenerCtx.masterVolume);

    // Register built-in mapping rules.
    m_mapper.RegisterDefaults();

    m_queue.Reset(cfg.queueCapacity);
    m_initialized = true;
    return true;
}

void AudioEngine::Shutdown()
{
    if (!m_initialized) return;

    m_queue.Clear();
    m_pendingIntents.clear();
    m_shapes.clear();
    m_frameBatch.Clear();
    m_filter.ResetCooldowns();

    if (m_backend)
        m_backend->Shutdown();

    m_initialized = false;
}

void AudioEngine::SetBackend(std::unique_ptr<IAudioBackend> backend)
{
    if (m_initialized) return;
    m_native = nullptr;
    m_customBackend = static_cast<bool>(backend);
    m_backend = std::move(backend);
}

// ── Per-frame ────────────────────────────────────────────────────────

bool AudioEngine::LoadBankAsync(const char* path)
{
    return m_initialized && m_native && path && m_native->LoadBankAsync(path);
}
BankStatus AudioEngine::PollBank()
{
    return m_initialized && m_native ? m_native->PollBank() : BankStatus::Idle;
}
bool AudioEngine::Pause(AudioPlayId id)
{
    return m_initialized && m_native && m_native->Pause(id);
}
bool AudioEngine::Resume(AudioPlayId id)
{
    return m_initialized && m_native && m_native->Resume(id);
}
PlaybackState AudioEngine::State(AudioPlayId id) const
{
    return m_initialized && m_native ? m_native->State(id) : PlaybackState::Finished;
}
PlaybackStats AudioEngine::Stats() const
{
    return m_initialized && m_native ? m_native->Stats() : PlaybackStats{};
}
std::uint64_t AudioEngine::ClockFrames() const
{
    return m_initialized && m_native ? m_native->ClockFrames() : 0;
}
AudioPlayId AudioEngine::PlayAt(const char* event, std::uint64_t frame, AudioObjectId object)
{
    return m_initialized && m_native && event ? m_native->PlayAt(event, frame, object) : AudioPlayId::kInvalid;
}
bool AudioEngine::LoadBank(const char* path)
{
    return m_initialized && path && m_backend->LoadBank(path);
}
void AudioEngine::UnloadBank(const char* path)
{
    if (m_initialized && path) m_backend->UnloadBank(path);
}
AudioPlayId AudioEngine::Play(const char* event, AudioObjectId object)
{
    return m_initialized && event ? m_backend->PostEvent(event, object) : AudioPlayId::kInvalid;
}
AudioPlayId AudioEngine::Play(const char* event, AudioObjectId object, const PlaybackOptions& options)
{
    return m_initialized && m_native && event
        ? m_native->Submit(event, object, 0, -1, nullptr, &options) : AudioPlayId::kInvalid;
}
AudioPlayId AudioEngine::PlayVoice(std::span<const float> samples, AudioObjectId object, float pitch, float range)
{
    return m_initialized && m_native ? m_native->PlayVoice(samples, object, pitch, range) : AudioPlayId::kInvalid;
}
bool AudioEngine::SetGain(AudioPlayId id, float gain, std::uint32_t milliseconds)
{
    return m_initialized && m_native && m_native->SetGain(id, gain, milliseconds);
}
bool AudioEngine::SetPitch(AudioPlayId id, float pitch)
{
    return m_initialized && m_native && m_native->SetPitch(id, pitch);
}
bool AudioEngine::FadeBus(AudioBus bus, float gain, std::uint32_t milliseconds)
{
    return m_initialized && m_native && m_native->FadeBus(bus, gain, milliseconds);
}
void AudioEngine::PauseAll()
{
    if (m_initialized && m_native) m_native->PauseAll();
}
void AudioEngine::ResumeAll()
{
    if (m_initialized && m_native) m_native->ResumeAll();
}
void AudioEngine::Stop(AudioPlayId id)
{
    if (m_initialized) m_backend->StopEvent(id);
}
bool AudioEngine::FadeOut(AudioPlayId id, std::uint32_t milliseconds)
{
    return m_initialized && m_native && m_native->FadeOut(id, milliseconds);
}
bool AudioEngine::IsPlaying(AudioPlayId id) const
{
    return m_initialized && m_native && m_native->IsPlaying(id);
}
bool AudioEngine::RenderOffline(std::span<float> stereo)
{
    return m_initialized && m_native && m_native->RenderOffline(stereo);
}
std::string AudioEngine::OutputName() const
{
    return m_initialized && m_native ? m_native->OutputName() : std::string{};
}
std::string AudioEngine::LastPlaybackError() const
{
    return m_native ? m_native->LastError() : std::string{};
}

void AudioEngine::SetListenerContext(const ListenerContext& ctx)
{
    if (!ctx.listenerTransform.position.IsFinite()) return;
    std::lock_guard lock(m_shapeMutex);
    const bool moved = ctx.listenerTransform.position != m_listenerCtx.listenerTransform.position;
    m_listenerCtx = ctx;

    if (m_backend)
        m_backend->SetListenerTransform(ctx.listenerTransform);
    if (m_native) m_native->SetRTPC(AudioObjectId::kInvalid, "MasterVolume", ctx.masterVolume);
    if (!moved) return;
    for (auto& [id, binding] : m_shapes)
    {
        const auto sample = ProjectEmitter(binding.shape, ctx.listenerTransform.position,
                                           binding.pose, &binding.sample);
        if (!sample) continue;
        const bool changed = sample->position != binding.sample.position ||
                             sample->distance != binding.sample.distance;
        binding.sample = *sample;
        if (changed) SendProjection(id, binding);
    }
}

void AudioEngine::PostIntent(const GameplayAudioIntent& intent)
{
    m_pendingIntents.push_back(intent);
}

void AudioEngine::Update(float dt)
{
    if (!m_initialized) return;

    float dtMs = dt * 1000.f;
    m_filter.Tick(dtMs);

    // Step 1: Map all pending intents → AudioEvents.
    m_frameBatch.Clear();
    if (!m_pendingIntents.empty())
    {
        // Distance culling in the mapper must see the audible point, even if
        // the owning transform is hundreds of metres away.
        std::lock_guard lock(m_shapeMutex);
        if (!m_shapes.empty())
            for (auto& intent : m_pendingIntents)
                if (const auto it = m_shapes.find(intent.sourceObject); it != m_shapes.end())
                    intent.sourceTransform.position = it->second.sample.position;
    }
    m_mapper.MapAll(m_pendingIntents, m_listenerCtx, m_frameBatch);
    m_pendingIntents.clear();

    // Step 2: Filter (cull, dedup, prioritise).
    m_filter.Filter(m_frameBatch);

    // Step 3: Push surviving events into the thread-safe queue.
    m_queue.PushBatch(m_frameBatch);
}

void AudioEngine::DispatchToBackend()
{
    if (!m_initialized || !m_backend) return;

    std::vector<AudioEvent> events;
    m_queue.Drain(events);

    for (auto& e : events)
    {
        // The shape owns Distance while bound. Ignore stale distances and
        // point transforms in events queued before the listener moved.
        {
            std::lock_guard lock(m_shapeMutex);
            const bool shaped = m_shapes.contains(e.gameObject);
            for (auto& rtpc : e.rtpcs)
                if (!shaped || rtpc.paramName != "Distance")
                    m_backend->SetRTPC(e.gameObject, rtpc.paramName.c_str(), rtpc.value);
            if (!shaped) m_backend->SetObjectTransform(e.gameObject, e.transform);
        }

        // Set switches.
        for (auto& sw : e.switches)
            m_backend->SetSwitch(e.gameObject, sw.groupName.c_str(), sw.valueName.c_str());

        // Post the event.
        if (m_native)
            m_native->Submit(e.eventName.c_str(), e.gameObject, 0, static_cast<int>(e.priority));
        else
            (void)Play(e.eventName.c_str(), e.gameObject);
    }

    // Let the backend do its per-frame processing (Wwise: RenderAudio).
    m_backend->RenderAudio();
}

// ── Game object helpers ──────────────────────────────────────────────

void AudioEngine::RegisterObject(AudioObjectId id)
{
    if (m_backend) m_backend->RegisterGameObject(id);
}

void AudioEngine::UnregisterObject(AudioObjectId id)
{
    {
        std::lock_guard lock(m_shapeMutex);
        m_shapes.erase(id);
    }
    if (m_backend)
    {
        m_backend->StopAll(id);
        m_backend->UnregisterGameObject(id);
    }
}

void AudioEngine::SetObjectTransform(AudioObjectId id, const AudioTransform& t)
{
    if (!m_backend) return;
    std::lock_guard lock(m_shapeMutex);
    auto it = m_shapes.find(id);
    if (it == m_shapes.end()) { m_backend->SetObjectTransform(id, t); return; }
    auto& binding = it->second;
    const auto sample = ProjectEmitter(binding.shape, m_listenerCtx.listenerTransform.position, t, &binding.sample);
    if (!sample) return;
    binding.pose = t;
    binding.sample = *sample;
    SendProjection(id, binding);
}

void AudioEngine::SendProjection(AudioObjectId owner, const Binding& binding)
{
    auto projected = binding.pose;
    projected.position = binding.sample.position;
    m_backend->SetObjectTransform(owner, projected);
    m_backend->SetRTPC(owner, "Distance", binding.sample.distance);
}

bool AudioEngine::SetEmitterShape(AudioObjectId owner, AudioShape shape, const AudioTransform& pose)
{
    if (!m_initialized || owner == AudioObjectId::kInvalid) return false;
    std::lock_guard lock(m_shapeMutex);
    if (m_shapes.size() >= kMaxAudioObjects && !m_shapes.contains(owner)) return false;
    const auto sample = ProjectEmitter(shape, m_listenerCtx.listenerTransform.position, pose);
    if (!sample) return false;
    const auto it = m_shapes.insert_or_assign(owner, Binding{std::move(shape), pose, *sample}).first;
    SendProjection(owner, it->second);
    return true;
}

bool AudioEngine::ClearEmitterShape(AudioObjectId owner)
{
    std::lock_guard lock(m_shapeMutex);
    const auto it = m_shapes.find(owner);
    if (it == m_shapes.end()) return false;
    m_backend->SetObjectTransform(owner, it->second.pose);
    if (m_native) m_native->ClearObjectRTPC(owner, "Distance");
    m_shapes.erase(it);
    return true;
}

std::optional<EmitterSample> AudioEngine::GetEmitterSample(AudioObjectId owner) const
{
    std::lock_guard lock(m_shapeMutex);
    const auto it = m_shapes.find(owner);
    if (it == m_shapes.end()) return {};
    return it->second.sample;
}

// ── State / Switch shortcuts ─────────────────────────────────────────

void AudioEngine::SetEnvironment(EnvironmentType env)
{
    if (!m_backend) return;

    const char* stateName = "Outdoor";
    switch (env)
    {
        case EnvironmentType::Indoor:     stateName = "Indoor";     break;
        case EnvironmentType::Cave:       stateName = "Cave";       break;
        case EnvironmentType::Forest:     stateName = "Forest";     break;
        case EnvironmentType::City:       stateName = "City";       break;
        case EnvironmentType::Dungeon:    stateName = "Dungeon";    break;
        case EnvironmentType::Underwater: stateName = "Underwater"; break;
        default: break;
    }
    m_backend->SetState("Environment", stateName);
}

void AudioEngine::SetSwitch(AudioObjectId owner, const char* group, const char* value)
{
    if (m_initialized && group && value) m_backend->SetSwitch(owner, group, value);
}

void AudioEngine::SetObjectRTPC(AudioObjectId owner, const char* param, float value)
{
    if (m_initialized && owner != AudioObjectId::kInvalid && param) m_backend->SetRTPC(owner, param, value);
}

void AudioEngine::ClearObjectRTPC(AudioObjectId owner, const char* param)
{
    if (m_initialized && m_native && param) m_native->ClearObjectRTPC(owner, param);
}

bool AudioEngine::GetVoiceInfo(AudioPlayId id, VoiceInfo& info) const
{
    return m_initialized && m_native && m_native->GetVoiceInfo(id, info);
}

void AudioEngine::SetGlobalRTPC(const char* param, float value)
{
    // Global RTPC — post on the invalid object (Wwise convention).
    if (m_backend)
        m_backend->SetRTPC(AudioObjectId::kInvalid, param, value);
}

// ── Diagnostics ──────────────────────────────────────────────────────

const AudioFilterStats& AudioEngine::GetFilterStats() const noexcept
{
    return m_filter.LastStats();
}

std::size_t AudioEngine::QueueDepth() const noexcept
{
    return m_queue.ApproxSize();
}

} // namespace SagaEngine::Audio
