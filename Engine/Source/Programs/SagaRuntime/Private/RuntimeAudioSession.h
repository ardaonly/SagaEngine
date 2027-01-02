// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <SagaEngine/Audio/AudioEngine.h>
#include <SagaEngine/Audio/Microphone.h>
#include <SagaEngine/Scripting/LowLevel/ISagaScriptHost.hpp>
#include <SagaRuntime/Play/RuntimePlayContracts.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace SagaRuntimeApp
{
class RuntimeWorld;

/// The game's sounds: the project's sound banks in the engine's sound engine,
/// heard from the primary camera. Scripts play events by name; a sound played
/// at an object follows it while it plays. Local microphone playback can
/// open the output on demand even without a sound bank. Headless runs never
/// open a device.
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
    /// refused. Without banks the output stays closed until a clip is played.
    [[nodiscard]] std::optional<std::string> Start(
        const std::optional<SagaRuntime::Play::RuntimeAudioSetArtifact>& audio, Output output);
    /// The world whose objects sounds come from. A new scene's world stops
    /// the sounds that followed the old scene's objects; the rest play on.
    void SetWorld(RuntimeWorld* world);
    /// Once a frame: moves the listener to the primary camera and each
    /// following sound to its object.
    void Update(float deltaSeconds);
    /// Once per graphical frame, on the window thread. Only this call can
    /// open the input device. Returns true while it is actually in use.
    bool PollMicrophone(bool focused, bool revoke, const std::function<bool()>& confirm,
        const std::function<std::unique_ptr<SagaEngine::Audio::Microphone>()>& open =
            SagaEngine::Audio::Microphone::Open);
    void Shutdown();

    [[nodiscard]] bool Playing() const noexcept { return ready_; }
    [[nodiscard]] bool HasEvent(const std::string& event) const { return events_.contains(event); }
    /// Mixes the next stereo block of an Offline session.
    [[nodiscard]] bool RenderOffline(std::span<float> interleavedStereo);

    [[nodiscard]] std::uint32_t Play(const std::string& event,
        SagaEngine::Scripting::ScriptEntityHandle entity) override;
    bool Stop(std::uint32_t play) override;
    [[nodiscard]] bool IsPlaying(std::uint32_t play) const override;
    /// The Audio package: music, volumes and live changes to sounds. Volumes
    /// and music stay when the scene changes.
    bool Mix(SagaEngine::Scripting::ScriptMixOperation operation, SagaEngine::Scripting::ScriptEntityHandle entity,
        std::uint32_t play, const std::string& event, const std::array<float, 8>& values, double& result) override;

private:
    /// All of them together, after the engine's own buses.
    static constexpr std::size_t kEverything = 4;
    [[nodiscard]] std::uint32_t Begin(const std::string& event, SagaEngine::Scripting::ScriptEntityHandle entity,
        const SagaEngine::Audio::PlaybackOptions* options, std::span<const float> voice = {});
    bool OpenOutput();
    bool MixMicrophone(SagaEngine::Scripting::ScriptMixOperation operation,
        SagaEngine::Scripting::ScriptEntityHandle entity, const std::array<float, 8>& values, double& result);
    void CloseMicrophone();
    void ClearRecording();
    void StopRecordingPlayback();
    [[nodiscard]] std::uint32_t PlayMusic(const std::string& event, std::uint32_t fadeMs);
    [[nodiscard]] bool Alive(std::uint32_t play) const;
    void ApplyVolume(std::size_t bus, std::uint32_t fadeMs);
    void DuckUnderSpeech();
    [[nodiscard]] std::optional<SagaEngine::Audio::AudioTransform> Pose(
        SagaEngine::Scripting::ScriptEntityHandle entity) const;
    void Forget(std::uint32_t play);

    SagaEngine::Audio::AudioEngine engine_;
    Output output_ = Output::Silent;
    std::unique_ptr<SagaEngine::Audio::Microphone> input_;
    bool requested_ = false;
    bool granted_ = false;
    bool unavailable_ = false;
    float level_ = 0;
    std::vector<float> history_;
    std::size_t head_ = 0, count_ = 0;
    std::vector<float> recording_;
    std::uint32_t recordingPlay_ = 0;
    bool started_ = false;
    bool ready_ = false;
    RuntimeWorld* world_ = nullptr;
    std::set<std::string> events_;
    std::set<std::string> warned_;
    /// Sounds playing at an object, by play id, and the objects they follow.
    std::map<std::uint32_t, SagaEngine::Scripting::ScriptEntityHandle> following_;
    std::map<std::uint64_t, int> registered_;

    std::uint32_t music_ = 0;
    std::string musicEvent_;
    bool musicPaused_ = false;
    std::array<float, kEverything + 1> volumes_{1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
    std::set<std::uint32_t> speech_;
    bool ducked_ = false;
    float duckLevel_ = 0.35f;
    float duckSeconds_ = 0.3f;
};

} // namespace SagaRuntimeApp
