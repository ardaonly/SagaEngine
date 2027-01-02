// SPDX-License-Identifier: MPL-2.0

#include "RuntimeCharacterAnimator.h"

#include <SagaEngine/Animation/PoseEvaluator.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace SagaRuntime::Play
{
namespace
{
using SagaEngine::Animation::AnimationClip;
using SagaEngine::Resources::CharacterRig;
using State = RuntimeCharacterAnimatorState;

std::size_t FindClip(const RuntimeCharacterAnimation& animation, const std::string_view name)
{
    for (std::size_t index = 0; index < animation.clips.size(); ++index)
        if (animation.clips[index].name == name) return index;
    return State::kNone;
}

const AnimationClip* RigClip(const RuntimeCharacterAnimation& animation, const CharacterRig& rig,
                             const std::size_t clip)
{
    if (clip >= animation.clips.size()) return nullptr;
    // Both lists come from the same model, so the place usually matches.
    const auto& name = animation.clips[clip].name;
    if (clip < rig.clips.size() && rig.clips[clip].name == name) return &rig.clips[clip];
    const auto found = std::find_if(rig.clips.begin(), rig.clips.end(),
        [&](const auto& each) { return each.name == name; });
    return found == rig.clips.end() ? nullptr : &*found;
}

double Length(const AnimationClip* clip) { return clip ? static_cast<double>(clip->duration) : 0.0; }

/// Where in a clip `time` is: round and round, or at most its end.
double Within(const double time, const double length, const bool loops)
{
    if (!(length > 0.0)) return 0.0;
    return loops ? std::fmod(time, length) : std::min(time, length);
}

const std::string& Wanted(const RuntimeCharacterAnimation& animation, const State& state)
{
    return !state.once.empty() ? state.once : !state.held.empty() ? state.held : animation.playing;
}

double ClipSpeed(const State& state)
{
    return state.clipOnce ? state.onceSpeed : state.held.empty() ? 1.0 : state.heldSpeed;
}

void Change(const RuntimeCharacterAnimation& animation, const CharacterRig& rig, State& state)
{
    const double seconds = state.nextChange.value_or(animation.transition);
    if (state.clip == State::kNone || !(seconds > 0.0)) state.changeSeconds = 0.0;
    else
    {
        if (state.changeSeconds > 0.0)
        {
            state.previous = State::kNone;
            state.still = state.pose.localPoses;
        }
        else
        {
            state.previous = state.clip;
            state.previousLoops = !state.clipOnce && animation.clips[state.clip].loop;
            state.previousTime = state.time;
            state.previousSpeed = ClipSpeed(state);
        }
        state.changeSeconds = seconds;
        state.changed = 0.0;
    }
    state.clip = FindClip(animation, Wanted(animation, state));
    state.clipOnce = !state.once.empty();
    state.finished = false;
    state.time = 0.0;
    state.length = Length(RigClip(animation, rig, state.clip));
}

void NoteEnd(State& state, const std::string& clip)
{
    if (state.ended.size() >= kMaximumEndedClips) state.ended.pop_front();
    state.ended.push_back(clip);
}

void MakePose(const RuntimeCharacterAnimation& animation, const CharacterRig& rig, State& state)
{
    using namespace SagaEngine::Animation;
    const auto at = [&](const std::size_t clip, const double time)
    {
        AnimationState sampled;
        sampled.clip = RigClip(animation, rig, clip);
        sampled.time = static_cast<float>(time);
        return sampled;
    };
    SamplePose(rig.skeleton, at(state.clip, state.time), state.pose.localPoses);
    if (state.changeSeconds > 0.0)
    {
        std::vector<LocalPose> from;
        if (state.previous == State::kNone) from = state.still;
        else SamplePose(rig.skeleton, at(state.previous, state.previousTime), from);
        const auto part = static_cast<float>(std::clamp(state.changed / state.changeSeconds, 0.0, 1.0));
        BlendPose(from, state.pose.localPoses, part * part * (3.0f - 2.0f * part));
        state.pose.localPoses = std::move(from);
    }
    ComputeSkinMatrices(rig.skeleton, state.pose);
}

bool Usable(const double speed) { return speed > 0.0 && speed <= kMaximumCharacterSpeed; }
} // namespace

void AdvanceCharacter(const RuntimeCharacterAnimation& animation, const CharacterRig& rig, State& state,
                      const double seconds)
{
    const double passed = state.paused || !std::isfinite(seconds) ? 0.0 : std::max(seconds, 0.0);
    const double step = passed * animation.speed * state.pace;
    if (state.clip == State::kNone || state.clipOnce != !state.once.empty() ||
        animation.clips[state.clip].name != Wanted(animation, state))
        Change(animation, rig, state);
    else
    {
        if (state.changeSeconds > 0.0)
        {
            state.changed += passed;
            if (state.changed >= state.changeSeconds) state.changeSeconds = 0.0;
            else if (state.previous != State::kNone)
                state.previousTime = Within(state.previousTime + step * state.previousSpeed,
                    Length(RigClip(animation, rig, state.previous)), state.previousLoops);
        }
        const bool loops = !state.clipOnce && animation.clips[state.clip].loop;
        const double time = state.time + step * ClipSpeed(state);
        state.time = Within(time, state.length, loops);
        if (!loops && !state.finished && passed > 0.0 && time >= state.length)
        {
            state.finished = true;
            NoteEnd(state, animation.clips[state.clip].name);
            if (state.clipOnce)
            {
                state.once.clear();
                Change(animation, rig, state);
            }
        }
    }
    state.nextChange.reset();
    MakePose(animation, rig, state);
}

bool KeepCharacterClip(const RuntimeCharacterAnimation& animation, State& state, const std::string_view clip,
                       const double speed)
{
    if (!Usable(speed) || FindClip(animation, clip) == State::kNone) return false;
    state.held = clip;
    state.heldSpeed = speed;
    return true;
}

bool PlayCharacterClipOnce(const RuntimeCharacterAnimation& animation, State& state, const std::string_view clip,
                           const double speed)
{
    if (!Usable(speed) || FindClip(animation, clip) == State::kNone) return false;
    state.once = clip;
    state.onceSpeed = speed;
    return true;
}

void StopCharacterClip(State& state)
{
    state.held.clear();
    state.once.clear();
}

bool CharacterClipShowing(const RuntimeCharacterAnimation& animation, const State& state, const std::string_view clip)
{
    if (Wanted(animation, state) != clip) return false;
    const bool shows = state.clip != State::kNone && state.clipOnce == !state.once.empty() &&
        animation.clips[state.clip].name == clip;
    return !shows || !state.finished;
}

double CharacterClipProgress(const State& state)
{
    return state.length > 0.0 ? std::clamp(state.time / state.length, 0.0, 1.0) : state.finished ? 1.0 : 0.0;
}

bool TakeEndedCharacterClip(State& state, const std::string_view clip)
{
    const auto found = std::find(state.ended.begin(), state.ended.end(), clip);
    if (found == state.ended.end()) return false;
    state.ended.erase(found);
    return true;
}
} // namespace SagaRuntime::Play
