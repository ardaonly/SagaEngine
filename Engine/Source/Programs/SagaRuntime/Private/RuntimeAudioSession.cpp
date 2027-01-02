// SPDX-License-Identifier: MPL-2.0
#include "RuntimeAudioSession.h"
#include "SagaEngine/Core/Platform/ProcessPaths.h"
#include "RuntimePlayWarnings.h"

#include "RuntimeScriptSession.h"

#include <algorithm>
#include <cstdio>
#include <utility>
#include <vector>

namespace SagaRuntimeApp
{
namespace Audio = SagaEngine::Audio;
namespace Scripting = SagaEngine::Scripting;
using SagaEngine::Scripting::ScriptEntityHandle;

namespace
{
// Entity handles are never 0, so they serve as the sound engine's object ids.
[[nodiscard]] Audio::AudioObjectId ObjectOf(const ScriptEntityHandle entity) noexcept
{
    return static_cast<Audio::AudioObjectId>(entity.value);
}

[[nodiscard]] Audio::AudioTransform PoseOf(const SagaEngine::Math::AffineTransform& transform)
{
    Audio::AudioTransform pose;
    pose.position = transform.position;
    // Saga cameras and objects face -Z with +Y up.
    pose.forward = transform.rotation.Rotate({0.0f, 0.0f, -1.0f});
    pose.up = transform.rotation.Rotate({0.0f, 1.0f, 0.0f});
    return pose;
}

[[nodiscard]] std::uint32_t Milliseconds(const float seconds) noexcept
{
    return static_cast<std::uint32_t>(std::clamp(seconds, 0.0f, 600.0f) * 1000.0f);
}
} // namespace

RuntimeAudioSession::~RuntimeAudioSession()
{
    Shutdown();
}

bool RuntimeAudioSession::OpenOutput()
{
    if (started_) return ready_;
    started_ = true;
    Audio::AudioEngineConfig config;
    config.useNullBackend = output_ == Output::Silent;
    config.offlineOutput = output_ == Output::Offline;
    if (!engine_.Initialize(config))
    {
        // No sound device is no reason to stop the game.
        std::printf("[sound] No sound device could be opened; the game plays without sound.\n");
        std::fflush(stdout);
        return false;
    }
    ready_ = output_ != Output::Silent;
    if (ready_)
        for (std::size_t bus = 0; bus < kEverything; ++bus) ApplyVolume(bus, 0);
    return true;
}

std::optional<std::string> RuntimeAudioSession::Start(
    const std::optional<SagaRuntime::Play::RuntimeAudioSetArtifact>& audio, const Output output)
{
    if (started_) return std::nullopt;
    output_ = output;
    if (!audio || audio->banks.empty() || !OpenOutput()) return std::nullopt;
    for (const auto& bank : audio->banks)
    {
        const auto path = SagaEngine::Core::PathToUtf8(bank.path);
        if (!engine_.LoadBank(path.c_str()))
        {
            const auto error = engine_.LastPlaybackError();
            engine_.Shutdown();
            ready_ = false;
            return "Sound bank " + bank.bankId + " could not be loaded" +
                (error.empty() ? std::string{"."} : ": " + error);
        }
    }
    events_.insert(audio->events.begin(), audio->events.end());
    if (ready_)
    {
        std::printf("[sound] %zu sound events from %zu banks on %s\n", events_.size(),
            audio->banks.size(), engine_.OutputName().c_str());
        std::fflush(stdout);
    }
    return std::nullopt;
}

void RuntimeAudioSession::SetWorld(RuntimeWorld* world)
{
    if (world == world_) return;
    CloseMicrophone();
    // The objects of the old world are gone; so are the sounds they made.
    if (ready_)
    {
        for (const auto& [play, entity] : following_)
            engine_.Stop(static_cast<Audio::AudioPlayId>(play));
        for (const auto& [object, uses] : registered_)
            engine_.UnregisterObject(static_cast<Audio::AudioObjectId>(object));
    }
    following_.clear();
    registered_.clear();
    world_ = world;
    // A game paused in the last scene is not paused in this one.
    if (ready_ && world_) engine_.ResumeAll();
}

void RuntimeAudioSession::Shutdown()
{
    if (world_) SetWorld(nullptr);
    else CloseMicrophone();
    output_ = Output::Silent;
    granted_ = unavailable_ = false;
    if (started_) engine_.Shutdown();
    started_ = false;
    ready_ = false;
}

std::optional<Audio::AudioTransform> RuntimeAudioSession::Pose(const ScriptEntityHandle entity) const
{
    if (!world_) return std::nullopt;
    const auto index = world_->IndexOf(entity);
    if (!index || world_->IsDestroyed(*index)) return std::nullopt;
    return PoseOf(world_->WorldTransforms().at(*index));
}

void RuntimeAudioSession::Update(const float deltaSeconds)
{
    if (!ready_) return;
    if (world_)
    {
        const auto transforms = world_->WorldTransforms();
        const auto& definitions = world_->Definitions();
        // The ears are where the game's view is: the last live primary camera.
        for (std::size_t index = definitions.size(); index-- > 0;)
        {
            if (!definitions[index].primaryCamera || world_->IsDestroyed(index)) continue;
            Audio::ListenerContext listener;
            listener.listenerTransform = PoseOf(transforms[index]);
            engine_.SetListenerContext(listener);
            break;
        }
        std::vector<std::uint32_t> ended;
        for (const auto& [play, entity] : following_)
        {
            const auto index = world_->IndexOf(entity);
            if (!Alive(play) || !index || world_->IsDestroyed(*index))
            {
                ended.push_back(play);
                continue;
            }
            engine_.SetObjectTransform(ObjectOf(entity), PoseOf(transforms[*index]));
        }
        for (const auto play : ended) Forget(play);
    }
    DuckUnderSpeech();
    engine_.Update(deltaSeconds);
    engine_.DispatchToBackend();
}

bool RuntimeAudioSession::RenderOffline(const std::span<float> interleavedStereo)
{
    return ready_ && engine_.RenderOffline(interleavedStereo);
}

std::uint32_t RuntimeAudioSession::Play(const std::string& event, const ScriptEntityHandle entity)
{
    return Begin(event, entity, nullptr);
}

std::uint32_t RuntimeAudioSession::Begin(const std::string& event, const ScriptEntityHandle entity,
    const Audio::PlaybackOptions* options, const std::span<const float> voice)
{
    if (!ready_) return 0;
    if (voice.empty() && !events_.contains(event))
    {
        // Said once per event, so a typo shows up without flooding the log.
        if (warned_.insert(event).second)
            WarnPlay("sound", "Runtime.Sound.EventMissing",
                     "No sound event is named \"" + event + "\".", event);
        return 0;
    }
    auto object = Audio::AudioObjectId::kInvalid;
    if (entity.IsValid())
    {
        const auto pose = Pose(entity);
        if (!pose) return 0;
        object = ObjectOf(entity);
        if (registered_[entity.value]++ == 0) engine_.RegisterObject(object);
        engine_.SetObjectTransform(object, *pose);
    }
    const auto play = static_cast<std::uint32_t>(!voice.empty() && options
        ? engine_.PlayVoice(voice, object, options->pitch, options->range)
        : options ? engine_.Play(event.c_str(), object, *options) : engine_.Play(event.c_str(), object));
    if (play == 0)
    {
        if (entity.IsValid() && --registered_[entity.value] == 0)
        {
            registered_.erase(entity.value);
            engine_.UnregisterObject(object);
        }
        return 0;
    }
    if (entity.IsValid()) following_[play] = entity;
    return play;
}

void RuntimeAudioSession::Forget(const std::uint32_t play)
{
    const auto found = following_.find(play);
    if (found == following_.end()) return;
    const auto entity = found->second;
    following_.erase(found);
    const auto uses = registered_.find(entity.value);
    if (uses != registered_.end() && --uses->second == 0)
    {
        registered_.erase(uses);
        engine_.UnregisterObject(ObjectOf(entity));
    }
}

bool RuntimeAudioSession::Stop(const std::uint32_t play)
{
    if (!ready_ || play == 0 || !Alive(play)) return false;
    engine_.Stop(static_cast<Audio::AudioPlayId>(play));
    Forget(play);
    return true;
}

bool RuntimeAudioSession::IsPlaying(const std::uint32_t play) const
{
    return ready_ && play != 0 && engine_.IsPlaying(static_cast<Audio::AudioPlayId>(play));
}

bool RuntimeAudioSession::Alive(const std::uint32_t play) const
{
    return play != 0 && engine_.State(static_cast<Audio::AudioPlayId>(play)) != Audio::PlaybackState::Finished;
}

void RuntimeAudioSession::ApplyVolume(const std::size_t bus, const std::uint32_t fadeMs)
{
    const auto kind = static_cast<Audio::AudioBus>(bus);
    const float duck = ducked_ && kind == Audio::AudioBus::Music ? duckLevel_ : 1.0f;
    (void)engine_.FadeBus(kind, volumes_[bus] * volumes_[kEverything] * duck, fadeMs);
}

void RuntimeAudioSession::DuckUnderSpeech()
{
    std::erase_if(speech_, [this](const std::uint32_t play) { return !Alive(play); });
    const bool speaking = std::any_of(speech_.begin(), speech_.end(),
        [this](const std::uint32_t play) { return IsPlaying(play); });
    if (speaking == ducked_) return;
    ducked_ = speaking;
    ApplyVolume(static_cast<std::size_t>(Audio::AudioBus::Music), Milliseconds(duckSeconds_));
}

std::uint32_t RuntimeAudioSession::PlayMusic(const std::string& event, const std::uint32_t fadeMs)
{
    // The same music goes on, so every scene may ask for it.
    if (Alive(music_) && musicEvent_ == event)
    {
        if (std::exchange(musicPaused_, false)) (void)engine_.Resume(static_cast<Audio::AudioPlayId>(music_));
        return music_;
    }
    Audio::PlaybackOptions options;
    options.bus = Audio::AudioBus::Music;
    options.loop = true;
    options.fadeInMs = fadeMs;
    const auto next = Begin(event, {}, &options);
    // A misspelled name leaves the old music on.
    if (next == 0) return 0;
    if (Alive(music_)) (void)engine_.FadeOut(static_cast<Audio::AudioPlayId>(music_), fadeMs);
    music_ = next;
    musicEvent_ = event;
    musicPaused_ = false;
    return next;
}

bool RuntimeAudioSession::Mix(const Scripting::ScriptMixOperation operation, const ScriptEntityHandle entity,
    const std::uint32_t play, const std::string& event, const std::array<float, 8>& values, double& result)
{
    using Operation = Scripting::ScriptMixOperation;
    const auto id = static_cast<Audio::AudioPlayId>(play);
    const auto answer = [&result](const bool did) { result = did ? 1.0 : 0.0; return true; };
    result = 0.0;
    if (operation >= Operation::MicEnable) return MixMicrophone(operation, entity, values, result);
    // Volumes are kept even where nothing can be heard, so a menu shows them.
    if (operation == Operation::SetGroup || operation == Operation::GetGroup)
    {
        if (values[0] < 0.0f || values[0] > static_cast<float>(kEverything)) return false;
        const auto group = static_cast<std::size_t>(values[0]);
        if (operation == Operation::GetGroup)
        {
            result = volumes_[group];
            return true;
        }
        if (values[1] < 0.0f) return false;
        volumes_[group] = std::min(values[1], 4.0f);
        if (ready_)
            for (std::size_t bus = 0; bus < kEverything; ++bus)
                if (group == bus || group == kEverything) ApplyVolume(bus, Milliseconds(values[2]));
        return answer(true);
    }
    if (operation == Operation::Duck)
    {
        if (values[0] < 0.0f || values[0] > 1.0f) return false;
        duckLevel_ = values[0];
        duckSeconds_ = values[1];
        if (ready_ && ducked_) ApplyVolume(static_cast<std::size_t>(Audio::AudioBus::Music), Milliseconds(duckSeconds_));
        return answer(true);
    }
    if (!ready_) return true;
    switch (operation)
    {
    case Operation::PlayMusic: result = PlayMusic(event, Milliseconds(values[0])); return true;
    case Operation::StopMusic:
    {
        const bool playing = Alive(music_);
        if (playing) (void)engine_.FadeOut(static_cast<Audio::AudioPlayId>(music_), Milliseconds(values[0]));
        music_ = 0;
        musicEvent_.clear();
        musicPaused_ = false;
        return answer(playing);
    }
    case Operation::PauseMusic:
    {
        const auto music = static_cast<Audio::AudioPlayId>(music_);
        const bool pause = values[0] != 0.0f;
        if (!Alive(music_) || pause == musicPaused_) return answer(false);
        musicPaused_ = pause;
        return answer(pause ? engine_.Pause(music) : engine_.Resume(music));
    }
    case Operation::MusicPlaying:
        return answer(Alive(music_) && engine_.State(static_cast<Audio::AudioPlayId>(music_)) !=
            Audio::PlaybackState::Paused && (event.empty() || event == musicEvent_));
    case Operation::Play:
    {
        Audio::PlaybackOptions options;
        options.gain = values[0];
        options.pitch = values[1];
        options.fadeInMs = Milliseconds(values[2]);
        if (values[3] >= 0.0f) options.loop = values[3] != 0.0f;
        if (values[4] >= static_cast<float>(kEverything)) return false;
        if (values[4] >= 0.0f) options.bus = static_cast<Audio::AudioBus>(static_cast<int>(values[4]));
        options.range = std::max(values[5], 0.0f);
        if (options.range > 0.0f && !entity.IsValid()) return false;
        const auto sound = Begin(event, entity, &options) & 0x7FFFFFFFu;
        if (sound != 0 && options.bus == Audio::AudioBus::Voice) speech_.insert(sound);
        result = sound;
        return true;
    }
    case Operation::SetVolume: return answer(engine_.SetGain(id, values[0], Milliseconds(values[1])));
    case Operation::SetPitch: return answer(engine_.SetPitch(id, values[0]));
    case Operation::FadeOut: return answer(Alive(play) && engine_.FadeOut(id, Milliseconds(values[0])));
    case Operation::Pause: return answer(engine_.Pause(id));
    case Operation::Resume: return answer(engine_.Resume(id));
    case Operation::PauseAll:
        if (values[0] != 0.0f) engine_.PauseAll();
        else engine_.ResumeAll();
        return answer(true);
    default: return false;
    }
}

} // namespace SagaRuntimeApp
