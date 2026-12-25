// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <SagaEngine/Audio/AudioEngine.h>
#include <SagaEngine/Scripting/LowLevel/ISagaScriptHost.hpp>
#include <SagaRuntime/Play/RuntimePlayContracts.hpp>

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>

namespace SagaRuntimeApp
{
class RuntimeWorld;

/// The game's sounds: the project's sound banks in the engine's sound engine,
/// heard from the primary camera. Scripts play events by name; a sound played
/// at an object follows it while it plays. A game without sound banks, a
/// headless run and a computer without a sound device all play nothing, and
/// every play then returns 0, so sound never stops a game from running.
class RuntimeAudioSession final : public SagaEngine::Scripting::ISagaScriptSoundPort
{
public:
    enum class Output
    {
        Speakers, ///< The default sound device.
        Silent,   ///< No device: headless runs and tests.
        Offline,  ///< No device; RenderOffline pulls the mix (tests).
    };

    RuntimeAudioSession() = default;
    ~RuntimeAudioSession() override;
    RuntimeAudioSession(const RuntimeAudioSession&) = delete;
    RuntimeAudioSession& operator=(const RuntimeAudioSession&) = delete;

    /// Loads every bank. Returns a message for a bank the sound engine
    /// refused; without banks or without a device it returns none and stays silent.
    [[nodiscard]] std::optional<std::string> Start(
        const std::optional<SagaRuntime::Play::RuntimeAudioSetArtifact>& audio, Output output);
    /// The world whose objects sounds come from. A new scene's world stops
    /// the sounds that followed the old scene's objects; the rest play on.
    void SetWorld(RuntimeWorld* world);
    /// Once a frame: moves the listener to the primary camera and each
    /// following sound to its object.
    void Update(float deltaSeconds);
    void Shutdown();

    [[nodiscard]] bool Playing() const noexcept { return ready_; }
    [[nodiscard]] bool HasEvent(const std::string& event) const { return events_.contains(event); }
    /// Mixes the next stereo block of an Offline session.
    [[nodiscard]] bool RenderOffline(std::span<float> interleavedStereo);

    [[nodiscard]] std::uint32_t Play(const std::string& event,
        SagaEngine::Scripting::ScriptEntityHandle entity) override;
    bool Stop(std::uint32_t play) override;
    [[nodiscard]] bool IsPlaying(std::uint32_t play) const override;

private:
    [[nodiscard]] std::optional<SagaEngine::Audio::AudioTransform> Pose(
        SagaEngine::Scripting::ScriptEntityHandle entity) const;
    void Forget(std::uint32_t play);

    SagaEngine::Audio::AudioEngine engine_;
    bool started_ = false;
    bool ready_ = false;
    RuntimeWorld* world_ = nullptr;
    std::set<std::string> events_;
    std::set<std::string> warned_;
    /// Sounds playing at an object, by play id, and the objects they follow.
    std::map<std::uint32_t, SagaEngine::Scripting::ScriptEntityHandle> following_;
    std::map<std::uint64_t, int> registered_;
};

} // namespace SagaRuntimeApp
