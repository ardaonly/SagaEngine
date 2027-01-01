// SPDX-License-Identifier: MPL-2.0

#include "RuntimeSpriteAnimator.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>

namespace SagaRuntime::Play
{
namespace
{
// Meters a second: slower than this across counts as standing still, and
// up or down as on the ground.
constexpr double kRunSpeed = 0.1;
constexpr double kAirSpeed = 0.5;

std::size_t FindClip(const RuntimeSpriteAnimation& animation, std::string_view name)
{
    for (std::size_t index = 0; index < animation.clips.size(); ++index)
        if (animation.clips[index].name == name) return index;
    return animation.clips.size();
}

/// The first of `names` the animation has, or clips.size().
std::size_t FirstClip(const RuntimeSpriteAnimation& animation, std::initializer_list<std::string_view> names)
{
    for (const auto name : names)
        if (const auto found = FindClip(animation, name); found < animation.clips.size()) return found;
    return animation.clips.size();
}

std::size_t SideMotionClip(const RuntimeSpriteAnimation& animation, const double vx, const double vy)
{
    if (vy > kAirSpeed) return FirstClip(animation, {"jump"});
    // Falling with no fall clip still reads better as the jump.
    if (vy < -kAirSpeed) return FirstClip(animation, {"fall", "jump"});
    if (std::fabs(vx) > kRunSpeed) return FirstClip(animation, {"run"});
    return FirstClip(animation, {"idle"});
}

std::size_t TopDownMotionClip(const RuntimeSpriteAnimation& animation, const bool moving,
                              const RuntimeSpriteFacing facing)
{
    const auto way = facing == RuntimeSpriteFacing::Up ? std::string_view{"up"}
        : facing == RuntimeSpriteFacing::Down ? std::string_view{"down"} : std::string_view{"side"};
    if (moving)
    {
        const auto walk = std::string{"walk-"} + std::string(way);
        return FirstClip(animation, {walk, "walk", "run"});
    }
    const auto idle = std::string{"idle-"} + std::string(way);
    return FirstClip(animation, {idle, "idle"});
}

void AddEvents(const RuntimeSpriteClip& clip, RuntimeSpriteAnimatorState& state, const std::size_t frame)
{
    for (const auto& event : clip.events)
    {
        if (event.frame != frame + 1) continue;
        state.events.push_back(event.name);
        if (state.events.size() > kMaximumSpriteEvents) state.events.pop_front();
    }
}
} // namespace

RuntimeSpriteFrame AdvanceSpriteAnimation(const RuntimeSpriteAnimation& animation,
                                          RuntimeSpriteAnimatorState& state,
                                          const double x, const double y, double seconds)
{
    if (animation.clips.empty()) return {};
    if (!std::isfinite(seconds) || seconds < 0.0) seconds = 0.0;
    // A frozen runner keeps its last pose instead of switching to idle.
    if (seconds == 0.0 && state.clip < animation.clips.size() &&
        state.frame < animation.clips[state.clip].frames.size())
        return {&animation.clips[state.clip].frames[state.frame], animation.faceMovement && state.facingLeft &&
            (!animation.topDown || state.facing == RuntimeSpriteFacing::Side)};
    double vx = 0.0;
    double vy = 0.0;
    if (state.hasLastPosition && seconds > 0.0)
    {
        vx = (x - state.lastX) / seconds;
        vy = (y - state.lastY) / seconds;
    }
    state.lastX = x;
    state.lastY = y;
    state.hasLastPosition = true;

    const bool moving = std::hypot(vx, vy) > kRunSpeed;
    if (animation.faceMovement)
    {
        if (vx < -kRunSpeed) state.facingLeft = true;
        else if (vx > kRunSpeed) state.facingLeft = false;
    }
    // Seen from above it faces the way it walks most, and keeps facing
    // that way once it stops.
    if (moving)
        state.facing = std::fabs(vx) >= std::fabs(vy) ? RuntimeSpriteFacing::Side
            : vy > 0.0 ? RuntimeSpriteFacing::Up : RuntimeSpriteFacing::Down;

    const auto count = animation.clips.size();
    auto wanted = count;
    if (!state.played.empty())
    {
        wanted = FindClip(animation, state.played);
        if (wanted >= count)
        {
            state.played.clear();
            state.speed = 1.0;
        }
    }
    const bool scripted = wanted < count;
    if (!scripted)
    {
        wanted = FindClip(animation, animation.playing);
        if (animation.followMotion)
        {
            const auto motion = animation.topDown ? TopDownMotionClip(animation, moving, state.facing)
                                                  : SideMotionClip(animation, vx, vy);
            if (motion < count) wanted = motion;
        }
    }
    if (wanted >= count) wanted = 0;
    if (wanted != state.clip)
    {
        state.clip = wanted;
        state.time = 0.0;
        state.frame = RuntimeSpriteAnimatorState::kNone;
    }
    else state.time += seconds * (scripted ? state.speed : 1.0);

    const auto& clip = animation.clips[state.clip];
    const bool faceLeft = animation.faceMovement && state.facingLeft &&
        (!animation.topDown || state.facing == RuntimeSpriteFacing::Side);
    const auto frames = clip.frames.size();
    if (frames == 0) return {nullptr, faceLeft};
    const auto raw = static_cast<std::size_t>(std::max(0.0, std::floor(state.time * clip.framesPerSecond)));
    std::size_t frame = 0;
    bool wrapped = false;
    if (clip.loop)
    {
        wrapped = raw >= frames;
        frame = raw % frames;
        // Keep the time small, so a long loop never loses precision.
        const auto period = static_cast<double>(frames) / clip.framesPerSecond;
        if (state.time >= period) state.time = std::fmod(state.time, period);
    }
    else
    {
        frame = std::min(raw, frames - 1);
        // A clip a script played once is over: the animation chooses again
        // from the next frame on.
        if (scripted && raw >= frames)
        {
            state.played.clear();
            state.speed = 1.0;
        }
    }

    const auto shown = state.frame;
    if (shown == RuntimeSpriteAnimatorState::kNone)
        for (std::size_t at = 0; at <= frame; ++at) AddEvents(clip, state, at);
    else if (wrapped)
    {
        for (auto at = shown + 1; at < frames; ++at) AddEvents(clip, state, at);
        for (std::size_t at = 0; at <= frame; ++at) AddEvents(clip, state, at);
    }
    else
        for (auto at = shown + 1; at <= frame; ++at) AddEvents(clip, state, at);
    state.frame = frame;
    return {&clip.frames[frame], faceLeft};
}

bool PlaySpriteClip(const RuntimeSpriteAnimation& animation, RuntimeSpriteAnimatorState& state,
                    const std::string_view clip, const double speed)
{
    if (!(std::isfinite(speed) && speed > 0.0 && speed <= 10.0) ||
        FindClip(animation, clip) >= animation.clips.size())
        return false;
    if (state.played != clip)
    {
        state.played = std::string(clip);
        // The same clip the animation chose itself goes on from where it is;
        // any other starts from its first frame at the next advance.
        if (state.clip != FindClip(animation, clip)) state.clip = RuntimeSpriteAnimatorState::kNone;
        else if (!animation.clips[state.clip].loop) state.clip = RuntimeSpriteAnimatorState::kNone;
    }
    state.speed = speed;
    return true;
}

void StopSpriteClip(RuntimeSpriteAnimatorState& state)
{
    state.played.clear();
    state.speed = 1.0;
}

bool SpriteClipShowing(const RuntimeSpriteAnimation& animation, const RuntimeSpriteAnimatorState& state,
                       const std::string_view clip)
{
    if (!state.played.empty()) return state.played == clip;
    return state.clip < animation.clips.size() && animation.clips[state.clip].name == clip;
}

int SpriteFrameShowing(const RuntimeSpriteAnimatorState& state)
{
    return state.frame == RuntimeSpriteAnimatorState::kNone ? 0 : static_cast<int>(state.frame) + 1;
}

bool TakeSpriteEvent(RuntimeSpriteAnimatorState& state, const std::string_view name)
{
    const auto found = std::find(state.events.begin(), state.events.end(), name);
    if (found == state.events.end()) return false;
    state.events.erase(found);
    return true;
}
} // namespace SagaRuntime::Play
