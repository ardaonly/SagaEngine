// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "AudioLabBank.h"
#include "AudioLabCrowd.h"
#include <future>
#include "SagaSandbox/Core/IScenario.h"

#include <SagaEngine/Audio/AudioEngine.h>
#include <SagaEngine/Audio/AudioTypes.h>
#include <SagaEngine/Math/Vec3.h>

#include <cstdint>
#include <string>
#include <vector>

namespace SagaSandbox
{

class AudioTestScenario final : public IScenario
{
public:
    static constexpr ScenarioDescriptor kDescriptor
    {
        .id          = "audio_test",
        .displayName = "Audio Lab",
        .category    = "Audio",
        .description = "Audition banks, monitor the stereo mix and stress physical and virtual voices.",
    };

    AudioTestScenario()  = default;
    ~AudioTestScenario() override = default;

    // ── IScenario ─────────────────────────────────────────────────────────────

    [[nodiscard]] const ScenarioDescriptor& GetDescriptor() const noexcept override
    {
        return kDescriptor;
    }

    void OnAttach(const ScenarioContext& ctx) override { m_offline = ctx.renderBackend == nullptr; }
    [[nodiscard]] bool OnInit()                          override;
    void               OnUpdate(float dt, uint64_t tick) override;
    void               OnShutdown()                      override;
    void               OnRenderDebugUI()                 override;

private:
    // ── ImGui panels ──────────────────────────────────────────────────────────

    void RenderEmitterPanel();
    void RenderEmitterTable();
    void RenderVariations();
    void RenderGeometry();
    void RenderCrowd();
    std::optional<SagaEngine::Audio::AudioShape> m_shape;
    int m_shapeKind{};
    float m_shapeRadius = 1.5f;
    bool m_manual{}, m_pointOnly{};
    SagaEngine::Audio::AudioPlayId m_river{};
    void RenderFilterStatsPanel();
    void RenderEventLogPanel();
    void RenderControlPanel();

    // ── Audio engine ──────────────────────────────────────────────────────────

    AudioLab::DemoBank m_demo;
    SagaEngine::Audio::AudioEngine m_audioEngine;
    SagaEngine::Audio::AudioCrowd m_crowd{m_audioEngine, AudioLab::PlazaConfig()};
    std::vector<SagaEngine::Audio::CrowdSource> m_walkers;
    int m_population = 512;
    bool m_plazaActive{};
    float m_plazaTime{};
    using PlayId = SagaEngine::Audio::AudioPlayId;
    PlayId m_music{}, m_preview{}, m_turbine{};
    SagaEngine::Audio::VoiceInfo m_lastStep{};
    bool m_hasStep{};
    int m_surface{};
    float m_intensity = 0.7f;
    std::vector<PlayId> m_ambient;
    std::string m_demoPath, m_notice, m_loadedPath, m_pendingPath;
    char m_bankPath[1024]{}, m_event[128]{"Lab_Bell"}, m_wave[1024]{"audio-preview.wav"};
    std::future<std::string> m_export;
    bool m_offline = false, m_ready = false;
    float m_master = 0.45f, m_effects = 1, m_musicGain = 0.75f, m_spamCredit = 0;
    double m_frames = 0;
    int m_seconds = 6;
    void RenderMix();
    void RenderBank();
    void AdvanceOffline(float dt);

    // ── Simulated 3D world ────────────────────────────────────────────────────

    struct AudioEmitter
    {
        SagaEngine::Audio::AudioObjectId id = SagaEngine::Audio::AudioObjectId::kInvalid;
        SagaEngine::Math::Vec3           position{};
        std::string                      label;
        float                            cooldown = 0.f;    ///< Seconds until next auto-fire.
        float                            interval = 1.f;    ///< Seconds between auto-fires.
        std::string                      intentType = "WeaponFired";
        SagaEngine::Audio::SurfaceType   surface = SagaEngine::Audio::SurfaceType::Default;
        bool                             autoFire = true;
    };

    std::vector<AudioEmitter> m_emitters;

    // ── Listener ──────────────────────────────────────────────────────────────

    SagaEngine::Math::Vec3 m_listenerPos{0.f, 0.f, 0.f};
    float                  m_listenerAngle = 0.f;   ///< Radians, orbits around origin.
    bool                   m_listenerOrbiting = true;
    float                  m_orbitRadius = 10.f;
    float                  m_orbitSpeed  = 0.5f;     ///< Rad/sec.

    // ── Event log ring buffer ─────────────────────────────────────────────────

    struct EventLogEntry
    {
        float       timestamp = 0.f;
        std::string text;
    };

    std::vector<EventLogEntry> m_eventLog;
    static constexpr std::size_t kMaxLogEntries = 128;

    float m_clock = 0.f;

    // ── Control state ─────────────────────────────────────────────────────────

    bool  m_paused       = false;
    float m_spamRate     = 0.f;     ///< Extra intents/sec stress test.
    int   m_spamCategory = 0;       ///< 0=Weapon, 1=Footstep, 2=Spell, 3=Impact
    std::uint32_t m_totalIntentsPosted   = 0;
    std::uint32_t m_totalEventsDispatched = 0;
};

} // namespace SagaSandbox
