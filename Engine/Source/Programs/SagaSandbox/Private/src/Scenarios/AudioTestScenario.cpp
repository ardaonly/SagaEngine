// SPDX-License-Identifier: MPL-2.0
/// @file AudioTestScenario.cpp
/// @brief Audio pipeline test scenario — exercises the full intent→dispatch chain.

#include "Scenarios/AudioTestScenario.h"
#include "SagaSandbox/Core/ScenarioRegistry.h"

#include <SagaEngine/Core/Log/Log.h>

#include <imgui.h>

#include <chrono>
#include <cmath>
#include <cstdio>

namespace SagaSandbox
{

SAGA_SANDBOX_REGISTER_SCENARIO(AudioTestScenario);

static constexpr const char* kTag = "AudioTestScenario";
static constexpr float kPi = 3.14159265358979323846f;

// ═════════════════════════════════════════════════════════════════════════════
//  Lifecycle
// ═════════════════════════════════════════════════════════════════════════════

bool AudioTestScenario::OnInit()
{
    LOG_INFO(kTag, "Initialising audio test scenario...");

    // ── Configure the filter ─────────────────────────────────────────────
    SagaEngine::Audio::AudioFilterConfig filterCfg;
    filterCfg.cullDistance       = 80.f;
    filterCfg.globalMaxPerFrame = 32;
    filterCfg.categoryWindowMs = 50.f;
    filterCfg.categoryLimits    = {
        { SagaEngine::Audio::AudioCategory::Weapon,   5, 100.f },
        { SagaEngine::Audio::AudioCategory::Footstep, 3,  80.f },
        { SagaEngine::Audio::AudioCategory::Spell,    4, 150.f },
        { SagaEngine::Audio::AudioCategory::Impact,   6,  60.f },
        { SagaEngine::Audio::AudioCategory::SFX,      8,  50.f },
    };

    SagaEngine::Audio::AudioEngineConfig cfg;
    cfg.filterConfig   = filterCfg;
    cfg.offlineOutput = m_offline;
    cfg.playback.physicalVoices = 16; // Make pressure visible on a small scene.
    if (!m_audioEngine.Initialize(cfg))
    {
        m_notice = m_audioEngine.LastPlaybackError();
        if (m_offline) return false;
        cfg.offlineOutput = m_offline = true;
        if (!m_audioEngine.Initialize(cfg)) return false;
    }
    try
    {
        m_demoPath = m_demo.Create();
        std::snprintf(m_bankPath, sizeof(m_bankPath), "%s", m_demoPath.c_str());
        const bool loaded = m_offline ? m_audioEngine.LoadBank(m_demoPath.c_str())
                                      : m_audioEngine.LoadBankAsync(m_demoPath.c_str());
        if (!loaded) throw std::runtime_error(m_audioEngine.LastPlaybackError());
        m_pendingPath = m_demoPath;
    }
    catch (const std::exception& e)
    {
        LOG_ERROR(kTag, "Audio lab setup failed: %s", e.what());
        m_audioEngine.Shutdown();
        return false;
    }

    // ── Register a custom mapping rule: "Explosion" ──────────────────────
    m_audioEngine.GetMapper().Register("Explosion",
        [](const SagaEngine::Audio::GameplayAudioIntent& intent,
           const SagaEngine::Audio::ListenerContext& /*ctx*/,
           SagaEngine::Audio::AudioEventBatch& out)
        {
            SagaEngine::Audio::AudioEvent e;
            e.eventName  = "Play_Explosion";
            e.gameObject = intent.sourceObject;
            e.category   = SagaEngine::Audio::AudioCategory::SFX;
            e.priority   = SagaEngine::Audio::AudioPriority::Critical;  // never culled
            e.transform.position = intent.sourceTransform.position;
            e.distance   = 0.f;   // will be re-computed, but intent is self-contained here
            out.Push(std::move(e));
        });

    // Keep built-in event names available to the user's audition bank.
    auto& mapper = m_audioEngine.GetMapper();
    for (const char* type : {"Footstep", "Impact", "SpellCastStarted", "WeaponFired", "Explosion"})
    {
        mapper.Register(std::string("Lab.") + type, [this, type](const auto& intent, const auto& ctx, auto& out) {
            auto source = intent;
            source.type = type;
            const auto first = out.Size();
            m_audioEngine.GetMapper().Map(source, ctx, out);
            for (auto i = first; i < out.Size(); ++i)
                out.events[i].eventName.insert(0, "Lab_");
        });
    }

    // ── Spawn emitters in a grid ─────────────────────────────────────────
    auto nextId = [n = std::uint64_t{1}]() mutable {
        return static_cast<SagaEngine::Audio::AudioObjectId>(n++);
    };

    // 4 weapon emitters at cardinal directions, distance 20m
    const char* weaponLabels[] = { "Turret N", "Turret E", "Turret S", "Turret W" };
    float angles[] = { 0.f, kPi * 0.5f, kPi, kPi * 1.5f };
    for (int i = 0; i < 4; ++i)
    {
        AudioEmitter em;
        em.id       = nextId();
        em.position = { std::cos(angles[i]) * 20.f, 0.f, std::sin(angles[i]) * 20.f };
        em.label    = weaponLabels[i];
        em.interval = 0.8f + static_cast<float>(i) * 0.3f;
        em.intentType = "WeaponFired";
        m_emitters.push_back(em);
        m_audioEngine.RegisterObject(em.id);
    }

    // 6 footstep emitters, scattered closer (5-15m)
    for (int i = 0; i < 6; ++i)
    {
        float a = (static_cast<float>(i) / 6.f) * 2.f * kPi;
        float r = 5.f + static_cast<float>(i % 3) * 5.f;

        AudioEmitter em;
        em.id       = nextId();
        em.position = { std::cos(a) * r, 0.f, std::sin(a) * r };
        em.label    = "Walker " + std::to_string(i);
        em.interval = 0.4f + static_cast<float>(i) * 0.05f;
        em.intentType = "Footstep";
        em.surface  = static_cast<SagaEngine::Audio::SurfaceType>(
                          static_cast<int>(SagaEngine::Audio::SurfaceType::Stone) + (i % 5));
        m_emitters.push_back(em);
        m_audioEngine.RegisterObject(em.id);
    }

    // 2 spell casters at distance 30m
    for (int i = 0; i < 2; ++i)
    {
        float a = kPi * 0.25f + static_cast<float>(i) * kPi;
        AudioEmitter em;
        em.id       = nextId();
        em.position = { std::cos(a) * 30.f, 0.f, std::sin(a) * 30.f };
        em.label    = "Mage " + std::to_string(i);
        em.interval = 2.0f;
        em.intentType = "SpellCastStarted";
        m_emitters.push_back(em);
        m_audioEngine.RegisterObject(em.id);
    }

    // 1 far explosion emitter at 90m (should be culled by distance)
    {
        AudioEmitter em;
        em.id       = nextId();
        em.position = { 90.f, 0.f, 0.f };
        em.label    = "Far Explosion";
        em.interval = 3.0f;
        em.intentType = "Explosion";
        m_emitters.push_back(em);
        m_audioEngine.RegisterObject(em.id);
    }

    // 1 impact emitter right next to the listener path
    {
        AudioEmitter em;
        em.id       = nextId();
        em.position = { 8.f, 0.f, 0.f };
        em.label    = "Impact Point";
        em.interval = 1.5f;
        em.intentType = "Impact";
        em.surface  = SagaEngine::Audio::SurfaceType::Metal;
        m_emitters.push_back(em);
        m_audioEngine.RegisterObject(em.id);
    }

    LOG_INFO(kTag, "Spawned %zu audio emitters, listener orbiting at r=%.0f",
             m_emitters.size(), m_orbitRadius);

    return true;
}

void AudioTestScenario::OnUpdate(float dt, [[maybe_unused]] uint64_t tick)
{
    using namespace SagaEngine::Audio;
    if (!m_pendingPath.empty())
    {
        const auto status = m_audioEngine.PollBank();
        if (status == BankStatus::Ready)
        {
            if (!m_loadedPath.empty() && m_loadedPath != m_demoPath && m_loadedPath != m_pendingPath)
                m_audioEngine.UnloadBank(m_loadedPath.c_str());
            m_loadedPath = m_pendingPath;
            m_pendingPath.clear();
            if (!m_ready)
            {
                m_audioEngine.SetGlobalRTPC("MasterVolume", m_master);
                m_audioEngine.SetGlobalRTPC("MusicVolume", m_musicGain);
                m_music = m_audioEngine.Play("Lab_Music");
                m_ready = true;
            }
        }
        else if (status == BankStatus::Failed)
        {
            m_notice = m_audioEngine.LastPlaybackError();
            m_pendingPath.clear();
        }
    }
    if (!m_ready || m_paused)
    {
        m_audioEngine.DispatchToBackend();
        AdvanceOffline(dt);
        return;
    }

    m_clock += dt;

    // ── Move listener in orbit ───────────────────────────────────────────
    if (m_listenerOrbiting)
    {
        m_listenerAngle += m_orbitSpeed * dt;
        if (m_listenerAngle > 2.f * kPi) m_listenerAngle -= 2.f * kPi;
    }
    m_listenerPos = {
        std::cos(m_listenerAngle) * m_orbitRadius,
        0.f,
        std::sin(m_listenerAngle) * m_orbitRadius
    };

    SagaEngine::Audio::ListenerContext lctx;
    lctx.listenerTransform.position = m_listenerPos;
    lctx.listenerTransform.forward  = { -std::cos(m_listenerAngle), 0.f, -std::sin(m_listenerAngle) };
    lctx.listenerTransform.up       = { 0.f, 1.f, 0.f };
    lctx.environment    = SagaEngine::Audio::EnvironmentType::Outdoor;
    lctx.isFirstPerson  = true;
    lctx.isInMenu       = false;
    lctx.masterVolume   = m_master;
    m_audioEngine.SetListenerContext(lctx);

    // ── Update emitter transforms ────────────────────────────────────────
    for (auto& em : m_emitters)
    {
        SagaEngine::Audio::AudioTransform t;
        t.position = em.position;
        m_audioEngine.SetObjectTransform(em.id, t);
    }

    // ── Auto-fire emitters ───────────────────────────────────────────────
    for (auto& em : m_emitters)
    {
        if (!em.autoFire) continue;

        em.cooldown -= dt;
        if (em.cooldown <= 0.f)
        {
            em.cooldown = em.interval;

            SagaEngine::Audio::GameplayAudioIntent intent;
            intent.type = "Lab." + em.intentType;
            intent.sourceObject = em.id;
            intent.sourceTransform.position = em.position;
            intent.surfaceType = em.surface;
            intent.intensity   = 0.8f;
            intent.weaponId    = 47;   // AK-47 as test
            intent.spellId     = 101;

            m_audioEngine.PostIntent(intent);
            ++m_totalIntentsPosted;

            // Log it
            if (m_eventLog.size() < kMaxLogEntries)
            {
                char buf[256];
                std::snprintf(buf, sizeof(buf), "[%.1fs] %s fired '%s' @ (%.0f, %.0f)",
                              m_clock, em.label.c_str(), em.intentType.c_str(),
                              em.position.x, em.position.z);
                m_eventLog.push_back({ m_clock, buf });
            }
            else
            {
                // Ring buffer: overwrite oldest
                auto idx = m_totalIntentsPosted % kMaxLogEntries;
                char buf[256];
                std::snprintf(buf, sizeof(buf), "[%.1fs] %s fired '%s' @ (%.0f, %.0f)",
                              m_clock, em.label.c_str(), em.intentType.c_str(),
                              em.position.x, em.position.z);
                m_eventLog[idx] = { m_clock, buf };
            }
        }
    }

    // ── Spam stress test ─────────────────────────────────────────────────
    if (m_spamRate > 0.f)
    {
        m_spamCredit += m_spamRate * std::clamp(dt, 0.f, 0.25f);
        const int spamCount = static_cast<int>(m_spamCredit);
        m_spamCredit -= float(spamCount);

        const char* spamTypes[] = { "WeaponFired", "Footstep", "SpellCastStarted", "Impact" };

        for (int i = 0; i < spamCount; ++i)
        {
            SagaEngine::Audio::GameplayAudioIntent intent;
            intent.type = std::string("Lab.") + spamTypes[m_spamCategory % 4];
            intent.sourceObject = static_cast<SagaEngine::Audio::AudioObjectId>(
                                      900 + (m_totalIntentsPosted % 50));
            intent.sourceTransform.position = {
                static_cast<float>((m_totalIntentsPosted * 7) % 100) - 50.f,
                0.f,
                static_cast<float>((m_totalIntentsPosted * 13) % 100) - 50.f
            };
            intent.intensity = 0.5f;
            m_audioEngine.PostIntent(intent);
            ++m_totalIntentsPosted;
        }
    }

    // ── Process audio pipeline ───────────────────────────────────────────
    m_audioEngine.Update(dt);

    // Count dispatched events (before dispatch clears the queue).
    m_totalEventsDispatched += static_cast<std::uint32_t>(m_audioEngine.QueueDepth());

    m_audioEngine.DispatchToBackend();
    AdvanceOffline(dt);
}

void AudioTestScenario::AdvanceOffline(float dt)
{
    if (!m_offline) return;
    m_frames += 48000.0 * std::clamp(dt, 0.f, 0.25f);
    std::array<float, 1024> pcm{};
    while (m_frames >= 1)
    {
        const auto n = std::min<size_t>(512, size_t(m_frames));
        if (!m_audioEngine.RenderOffline(std::span(pcm).first(n * 2))) break;
        m_frames -= double(n);
    }
}

void AudioTestScenario::OnShutdown()
{
    LOG_INFO(kTag, "Shutting down audio test scenario...");

    for (auto& em : m_emitters)
        m_audioEngine.UnregisterObject(em.id);

    if (m_export.valid()) m_export.wait();
    m_emitters.clear();
    m_eventLog.clear();
    m_audioEngine.Shutdown();
    m_demo.Clear();

    LOG_INFO(kTag, "Audio test scenario shut down. Total intents posted: %u, dispatched: %u",
             m_totalIntentsPosted, m_totalEventsDispatched);
}

// ═════════════════════════════════════════════════════════════════════════════
//  Debug UI
// ═════════════════════════════════════════════════════════════════════════════

void AudioTestScenario::OnRenderDebugUI()
{
    RenderMix();
    RenderBank();
    RenderControlPanel();
    RenderEmitterPanel();
    RenderFilterStatsPanel();
    RenderEventLogPanel();
}

// ── Control Panel ────────────────────────────────────────────────────────────

void AudioTestScenario::RenderControlPanel()
{
    ImGui::SetNextWindowPos(ImVec2(10, 10), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(340, 260), ImGuiCond_FirstUseEver);

    if (ImGui::Begin("Audio Controls"))
    {
        ImGui::Checkbox("Freeze emitters", &m_paused);
        ImGui::Separator();

        ImGui::Text("Listener");
        ImGui::Checkbox("Orbiting", &m_listenerOrbiting);
        ImGui::SliderFloat("Orbit Radius", &m_orbitRadius, 2.f, 50.f);
        ImGui::SliderFloat("Orbit Speed", &m_orbitSpeed, 0.1f, 3.f);
        ImGui::Text("Position: (%.1f, %.1f, %.1f)", m_listenerPos.x, m_listenerPos.y, m_listenerPos.z);

        ImGui::Separator();
        ImGui::Text("Stress Test");
        ImGui::SliderFloat("Spam Rate (evt/sec)", &m_spamRate, 0.f, 500.f);
        const char* spamLabels[] = { "Weapon", "Footstep", "Spell", "Impact" };
        ImGui::Combo("Spam Category", &m_spamCategory, spamLabels, 4);

        ImGui::Separator();
        ImGui::Text("Totals");
        ImGui::Text("  Intents posted:    %u", m_totalIntentsPosted);
        ImGui::Text("  Submitted events: %u", m_totalEventsDispatched);
        ImGui::Text("  Queue depth:       %zu", m_audioEngine.QueueDepth());
        ImGui::Text("  Clock:             %.1f s", m_clock);
    }
    ImGui::End();
}

// ── Emitter Panel ────────────────────────────────────────────────────────────

void AudioTestScenario::RenderEmitterPanel()
{
    ImGui::SetNextWindowPos(ImVec2(10, 280), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(450, 300), ImGuiCond_FirstUseEver);

    if (ImGui::Begin("Audio Emitters"))
    {
        if (ImGui::BeginTabBar("Sources"))
        {
            if (ImGui::BeginTabItem("Spatial view"))
            {
                const auto start = ImGui::GetCursorScreenPos();
                const auto size = ImGui::GetContentRegionAvail();
                const float radius = std::max(1.f, std::min(size.x, size.y) * 0.46f);
                const float scale = radius / std::max(32.f, m_orbitRadius + 2);
                const ImVec2 center(start.x + size.x * 0.5f, start.y + size.y * 0.5f);
                auto point = [&](float x, float z) { return ImVec2(center.x + scale*x, center.y + scale*z); };
                auto* draw = ImGui::GetWindowDrawList();
                for (int i = 1; i <= 3; ++i)
                    draw->AddCircle(center, scale * 10 * i, IM_COL32(90,130,170,110), 64);
                for (const auto& e : m_emitters)
                    draw->AddCircleFilled(point(e.position.x, e.position.z), 4.f,
                        e.autoFire ? IM_COL32(151,180,255,255) : IM_COL32(112,112,112,255));
                for (size_t i = 0; i < m_ambient.size(); ++i)
                {
                    const float angle = float(i) * kPi / 24;
                    const bool real = m_audioEngine.IsPlaying(m_ambient[i]);
                    draw->AddCircleFilled(point(10 * std::cos(angle), 10 * std::sin(angle)), 2.4f,
                        real ? IM_COL32(90,235,168,255) : IM_COL32(105,112,124,255));
                }
                auto listener = point(m_listenerPos.x, m_listenerPos.z);
                draw->AddLine(listener, center, IM_COL32(255,195,90,130), 1.5f);
                draw->AddCircleFilled(listener, 5.5f, IM_COL32(255,195,90,255));
                ImGui::TextUnformatted("Amber: listener   Blue: emitters");
                ImGui::TextUnformatted("Green: mixed      Grey: virtual or off");
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Emitter controls"))
            {
                RenderEmitterTable();
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
    }
    ImGui::End();
}

void AudioTestScenario::RenderEmitterTable()
{
    ImGui::Columns(5, "emitters");
    ImGui::SetColumnWidth(0, 100);
    ImGui::SetColumnWidth(1, 100);
    ImGui::SetColumnWidth(2, 80);
    ImGui::SetColumnWidth(3, 80);
    ImGui::SetColumnWidth(4, 60);

    ImGui::Text("Label");      ImGui::NextColumn();
    ImGui::Text("Type");       ImGui::NextColumn();
    ImGui::Text("Pos XZ");     ImGui::NextColumn();
    ImGui::Text("Dist");       ImGui::NextColumn();
    ImGui::Text("Auto");       ImGui::NextColumn();
    ImGui::Separator();

    for (std::size_t i = 0; i < m_emitters.size(); ++i)
    {
        auto& em = m_emitters[i];
        float dx = em.position.x - m_listenerPos.x;
        float dz = em.position.z - m_listenerPos.z;
        float dist = std::sqrt(dx * dx + dz * dz);

        ImGui::Text("%s", em.label.c_str());          ImGui::NextColumn();
        ImGui::Text("%s", em.intentType.c_str());     ImGui::NextColumn();
        ImGui::Text("%.0f,%.0f", em.position.x, em.position.z); ImGui::NextColumn();
        ImGui::Text("%.1fm", dist);                   ImGui::NextColumn();

        ImGui::PushID(static_cast<int>(i));
        ImGui::Checkbox("##auto", &em.autoFire);
        ImGui::PopID();
        ImGui::NextColumn();
    }

    ImGui::Columns(1);
}

// ── Filter Stats Panel ───────────────────────────────────────────────────────

void AudioTestScenario::RenderFilterStatsPanel()
{
    ImGui::SetNextWindowPos(ImVec2(360, 10), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(280, 200), ImGuiCond_FirstUseEver);

    if (ImGui::Begin("Audio Filter Stats"))
    {
        const auto& s = m_audioEngine.GetFilterStats();

        ImGui::Text("Last Frame:");
        ImGui::Text("  Input events:    %u", s.totalIn);
        ImGui::Text("  Passed through:  %u", s.passedOut);
        ImGui::Separator();
        ImGui::Text("Culled breakdown:");
        ImGui::Text("  Distance:   %u", s.culledDistance);
        ImGui::Text("  Cooldown:   %u", s.culledCooldown);
        ImGui::Text("  Dedup:      %u", s.culledDedup);
        ImGui::Text("  Voice Limit:%u", s.culledLimit);

        float passRate = s.totalIn > 0
            ? 100.f * static_cast<float>(s.passedOut) / static_cast<float>(s.totalIn)
            : 0.f;
        ImGui::Separator();
        ImGui::Text("Pass rate: %.1f%%", passRate);

        // Visual bar
        ImGui::ProgressBar(passRate / 100.f, ImVec2(-1, 0), "");
    }
    ImGui::End();
}

// ── Event Log Panel ──────────────────────────────────────────────────────────

void AudioTestScenario::RenderEventLogPanel()
{
    ImGui::SetNextWindowPos(ImVec2(470, 280), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(340, 300), ImGuiCond_FirstUseEver);

    if (ImGui::Begin("Audio Event Log"))
    {
        // Show most recent entries at top.
        ImGui::BeginChild("log_scroll", ImVec2(0, 0), false, ImGuiWindowFlags_HorizontalScrollbar);

        // Iterate in reverse order for most-recent-first.
        for (auto it = m_eventLog.rbegin(); it != m_eventLog.rend(); ++it)
            ImGui::TextUnformatted(it->text.c_str());

        ImGui::EndChild();
    }
    ImGui::End();
}

void AudioTestScenario::RenderMix()
{
    using namespace SagaEngine::Audio;
    ImGui::SetNextWindowPos(ImVec2(650, 10), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(425, 260), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Audio Lab | Master"))
    {
        const auto s = m_audioEngine.Stats();
        ImGui::TextWrapped("%s", m_audioEngine.OutputName().c_str());
        ImGui::Text("Physical %u / 16    Virtual %u    Paused %u", s.physical, s.virtualized, s.paused);
        ImGui::Text("Streams %u    PCM %.2f MiB    Scheduled %u", s.streams,
                    double(s.residentBytes) / 1048576, s.scheduled);
        ImGui::Text("Stolen %llu    Restored %llu    Rejected %llu",
                    (unsigned long long)s.stolen, (unsigned long long)s.promotions, (unsigned long long)s.rejected);
        auto meter = [](const char* channel, float peak, float rms) {
            char label[80];
            std::snprintf(label, sizeof(label), "%s    Peak %5.1f    RMS %5.1f dBFS", channel,
                20 * std::log10(std::max(0.00001f, peak)), 20 * std::log10(std::max(0.00001f, rms)));
            ImGui::ProgressBar(peak, ImVec2(-1, 15), label);
        };
        meter("L", s.peakLeft, s.rmsLeft);
        meter("R", s.peakRight, s.rmsRight);
        ImGui::Text("Limiter %.1f dB    Pre-limit overs %llu", s.gainReductionDb,
                    (unsigned long long)s.overRangeSamples);
        if (ImGui::SliderFloat("Master", &m_master, 0, 1)) m_audioEngine.SetGlobalRTPC("MasterVolume", m_master);
        if (ImGui::SliderFloat("Music", &m_musicGain, 0, 1)) m_audioEngine.SetGlobalRTPC("MusicVolume", m_musicGain);
        if (ImGui::SliderFloat("Effects", &m_effects, 0, 2)) m_audioEngine.SetGlobalRTPC("EffectsVolume", m_effects);
    }
    ImGui::End();
}

void AudioTestScenario::RenderBank()
{
    using namespace SagaEngine::Audio;
    ImGui::SetNextWindowPos(ImVec2(820, 280), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(445, 420), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Audio Lab | Playback"))
    {
        if (m_export.valid() && m_export.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
            m_notice = m_export.get();
        ImGui::BeginDisabled(!m_ready);
        const auto music = m_audioEngine.State(m_music);
        if (music == PlaybackState::Finished)
        {
            if (ImGui::Button("Play music")) m_music = m_audioEngine.Play("Lab_Music");
        }
        else if (music == PlaybackState::Paused)
        {
            if (ImGui::Button("Resume music")) m_audioEngine.Resume(m_music);
        }
        else if (ImGui::Button("Pause music")) m_audioEngine.Pause(m_music);
        ImGui::SameLine();
        if (ImGui::Button("Fade 1s")) m_audioEngine.FadeOut(m_music, 1000);
        ImGui::SameLine();
        if (ImGui::Button("Chime in 1s"))
            (void)m_audioEngine.PlayAt("Lab_Bell", m_audioEngine.ClockFrames() + 48000);
        if (ImGui::Button(m_ambient.empty() ? "Add 48 spatial loops" : "Clear spatial loops"))
        {
            if (m_ambient.empty())
            {
                for (unsigned i = 0; i < 48; ++i)
                {
                    const auto owner = static_cast<AudioObjectId>(2000 + i);
                    const float angle = float(i) * kPi / 24.f;
                    AudioTransform transform;
                    transform.position = {10 * std::cos(angle), 0, 10 * std::sin(angle)};
                    m_audioEngine.RegisterObject(owner);
                    m_audioEngine.SetObjectTransform(owner, transform);
                    m_ambient.push_back(m_audioEngine.Play("Lab_Air", owner));
                }
            }
            else
            {
                for (unsigned i = 0; i < m_ambient.size(); ++i)
                    m_audioEngine.UnregisterObject(static_cast<AudioObjectId>(2000 + i));
                m_ambient.clear();
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("8 chimes"))
            for (int i = 0; i < 8; ++i) (void)m_audioEngine.Play("Lab_Bell");
        ImGui::EndDisabled();
        ImGui::Separator();
        ImGui::InputText("Bank JSON", m_bankPath, sizeof(m_bankPath));
        ImGui::BeginDisabled(!m_pendingPath.empty());
        if (ImGui::Button("Load bank"))
        {
            std::error_code ec;
            const std::string input(m_bankPath);
            const auto file = std::filesystem::canonical(
                std::filesystem::path(std::u8string(input.begin(), input.end())), ec);
            if (ec) m_notice = ec.message();
            else
            {
                const auto path = AudioLab::Utf8(file);
                if (m_audioEngine.LoadBankAsync(path.c_str())) { m_pendingPath = path; m_notice.clear(); }
                else m_notice = m_audioEngine.LastPlaybackError();
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Use demo"))
        {
            if (!m_loadedPath.empty() && m_loadedPath != m_demoPath)
                m_audioEngine.UnloadBank(m_loadedPath.c_str());
            std::snprintf(m_bankPath, sizeof(m_bankPath), "%s", m_demoPath.c_str());
            m_loadedPath = m_demoPath;
            std::snprintf(m_event, sizeof(m_event), "Lab_Bell");
        }
        ImGui::SameLine();
        if (ImGui::Button("Unload custom") && !m_loadedPath.empty() && m_loadedPath != m_demoPath)
        {
            m_audioEngine.UnloadBank(m_loadedPath.c_str());
            m_loadedPath = m_demoPath;
        }
        ImGui::EndDisabled();
        ImGui::TextWrapped("%s", m_pendingPath.empty() ? m_loadedPath.c_str() : "Preparing bank...");
        ImGui::InputText("Event", m_event, sizeof(m_event));
        if (ImGui::Button("Play event"))
        {
            m_audioEngine.Stop(m_preview);
            m_preview = m_audioEngine.Play(m_event);
            m_notice = m_preview == PlayId::kInvalid ? m_audioEngine.LastPlaybackError() : "";
        }
        ImGui::SameLine();
        if (ImGui::Button("Stop event")) m_audioEngine.Stop(m_preview);
        ImGui::Separator();
        ImGui::InputText("Output WAV", m_wave, sizeof(m_wave));
        ImGui::SliderInt("Seconds", &m_seconds, 1, 60);
        ImGui::BeginDisabled(m_export.valid() || m_loadedPath.empty() || !m_pendingPath.empty());
        if (ImGui::Button("Render event to WAV"))
        {
            m_notice = "Rendering...";
            m_export = std::async(std::launch::async, [bank = m_loadedPath, name = std::string(m_event),
                file = std::string(m_wave), duration = unsigned(m_seconds)]() -> std::string {
                try
                {
                    AudioLab::Export(bank.c_str(), name.c_str(), file.c_str(), duration);
                    return "Rendered " + file;
                }
                catch (const std::exception& e) { return e.what(); }
            });
        }
        ImGui::EndDisabled();
        ImGui::TextWrapped("%s", m_notice.c_str());
    }
    ImGui::End();
}

} // namespace SagaSandbox
