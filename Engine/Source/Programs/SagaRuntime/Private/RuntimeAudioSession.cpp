// SPDX-License-Identifier: MPL-2.0
#include "RuntimeAudioSession.h"
#include "SagaEngine/Core/Platform/ProcessPaths.h"
#include "RuntimePlayWarnings.h"

#include "RuntimeScriptSession.h"

#include <cstdio>
#include <vector>

namespace SagaRuntimeApp
{
namespace Audio = SagaEngine::Audio;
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
} // namespace

RuntimeAudioSession::~RuntimeAudioSession()
{
    Shutdown();
}

std::optional<std::string> RuntimeAudioSession::Start(
    const std::optional<SagaRuntime::Play::RuntimeAudioSetArtifact>& audio, const Output output)
{
    if (started_ || !audio || audio->banks.empty()) return std::nullopt;
    started_ = true;
    Audio::AudioEngineConfig config;
    config.useNullBackend = output == Output::Silent;
    config.offlineOutput = output == Output::Offline;
    if (!engine_.Initialize(config))
    {
        // No sound device is no reason to stop the game.
        std::printf("[sound] No sound device could be opened; the game plays without sound.\n");
        std::fflush(stdout);
        return std::nullopt;
    }
    for (const auto& bank : audio->banks)
    {
        const auto path = SagaEngine::Core::PathToUtf8(bank.path);
        if (!engine_.LoadBank(path.c_str()))
        {
            const auto error = engine_.LastPlaybackError();
            engine_.Shutdown();
            return "Sound bank " + bank.bankId + " could not be loaded" +
                (error.empty() ? std::string{"."} : ": " + error);
        }
    }
    events_.insert(audio->events.begin(), audio->events.end());
    ready_ = output != Output::Silent;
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
}

void RuntimeAudioSession::Shutdown()
{
    SetWorld(nullptr);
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
            if (!engine_.IsPlaying(static_cast<Audio::AudioPlayId>(play)) || !index ||
                world_->IsDestroyed(*index))
            {
                ended.push_back(play);
                continue;
            }
            engine_.SetObjectTransform(ObjectOf(entity), PoseOf(transforms[*index]));
        }
        for (const auto play : ended) Forget(play);
    }
    engine_.Update(deltaSeconds);
    engine_.DispatchToBackend();
}

bool RuntimeAudioSession::RenderOffline(const std::span<float> interleavedStereo)
{
    return ready_ && engine_.RenderOffline(interleavedStereo);
}

std::uint32_t RuntimeAudioSession::Play(const std::string& event, const ScriptEntityHandle entity)
{
    if (!ready_) return 0;
    if (!events_.contains(event))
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
    const auto play = static_cast<std::uint32_t>(engine_.Play(event.c_str(), object));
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
    if (!ready_ || play == 0 || !engine_.IsPlaying(static_cast<Audio::AudioPlayId>(play))) return false;
    engine_.Stop(static_cast<Audio::AudioPlayId>(play));
    Forget(play);
    return true;
}

bool RuntimeAudioSession::IsPlaying(const std::uint32_t play) const
{
    return ready_ && play != 0 && engine_.IsPlaying(static_cast<Audio::AudioPlayId>(play));
}

} // namespace SagaRuntimeApp
