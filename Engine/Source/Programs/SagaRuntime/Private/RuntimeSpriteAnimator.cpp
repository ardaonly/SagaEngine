// SPDX-License-Identifier: MPL-2.0

#include "RuntimeSpriteAnimator.h"

#include <algorithm>
#include <cmath>
#include <string_view>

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
} // namespace

RuntimeSpriteFrame AdvanceSpriteAnimation(const RuntimeSpriteAnimation& animation,
                                          RuntimeSpriteAnimatorState& state,
                                          const double x, const double y, double seconds)
{
    if (animation.clips.empty()) return {};
    if (!std::isfinite(seconds) || seconds < 0.0) seconds = 0.0;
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

    auto wanted = FindClip(animation, animation.playing);
    if (animation.followMotion)
    {
        const std::string_view motion = vy > kAirSpeed ? "jump"
            : vy < -kAirSpeed ? "fall"
            : std::fabs(vx) > kRunSpeed ? "run" : "idle";
        if (const auto found = FindClip(animation, motion); found < animation.clips.size()) wanted = found;
        // Falling with no fall clip still reads better as the jump.
        else if (motion == "fall")
            if (const auto jump = FindClip(animation, "jump"); jump < animation.clips.size()) wanted = jump;
    }
    if (wanted >= animation.clips.size()) wanted = 0;
    if (wanted != state.clip)
    {
        state.clip = wanted;
        state.time = 0.0;
    }
    else state.time += seconds;

    if (animation.faceMovement)
    {
        if (vx < -kRunSpeed) state.facingLeft = true;
        else if (vx > kRunSpeed) state.facingLeft = false;
    }

    const auto& clip = animation.clips[state.clip];
    const auto count = clip.frames.size();
    if (count == 0) return {nullptr, animation.faceMovement && state.facingLeft};
    auto frame = static_cast<std::size_t>(std::floor(state.time * clip.framesPerSecond));
    if (clip.loop)
    {
        frame %= count;
        // Keep the time small, so a long loop never loses precision.
        const auto period = static_cast<double>(count) / clip.framesPerSecond;
        if (state.time >= period) state.time = std::fmod(state.time, period);
    }
    else frame = std::min(frame, count - 1);
    return {&clip.frames[frame], animation.faceMovement && state.facingLeft};
}
} // namespace SagaRuntime::Play
