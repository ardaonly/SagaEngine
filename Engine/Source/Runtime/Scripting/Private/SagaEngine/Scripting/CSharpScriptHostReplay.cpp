// SPDX-License-Identifier: MPL-2.0
#include "CSharpScriptHostImpl.hpp"

#include <cmath>
#include <utility>

namespace SagaEngine::Scripting
{
// Mirrors ReplayOperation in the bridge. All entity reads and writes go
// through the ordinary capability-checked callbacks on the managed side.
int CSharpScriptHost::Impl::ReplayPoseCallback(std::int64_t context, int command, double milliseconds,
                                               float* data, int length) noexcept
{
    constexpr int invalid = static_cast<int>(NativeCallbackStatus::InvalidArgument);
    constexpr int failed = static_cast<int>(NativeCallbackStatus::OperationFailed);
    constexpr int ok = static_cast<int>(NativeCallbackStatus::Ok);
    enum Operation { Begin, Append, Sample, Clear };
    try
    {
        auto* host = LookupContext(context);
        auto* instance = host ? host->FindInstanceByContext(context) : nullptr;
        if (!instance) return invalid;
        auto& track = instance->replayTrack;
        if (command == Clear)
        {
            track = {};
            return ok;
        }
        if (!data || length != 10 || !std::isfinite(milliseconds) ||
            milliseconds < 0 || milliseconds > UINT32_MAX) return invalid;
        if (command == Sample)
        {
            const auto pose = track.Sample(milliseconds);
            if (!pose) return failed;
            const auto& p = pose->position;
            const auto& q = pose->rotation;
            const auto& s = pose->scale;
            data[0] = p.x; data[1] = p.y; data[2] = p.z;
            data[3] = q.x; data[4] = q.y; data[5] = q.z; data[6] = q.w;
            data[7] = s.x; data[8] = s.y; data[9] = s.z;
            return ok;
        }
        if (milliseconds != std::floor(milliseconds)) return invalid;
        Math::Transform pose;
        pose.position = {data[0], data[1], data[2]};
        pose.rotation = {data[3], data[4], data[5], data[6]};
        pose.scale = {data[7], data[8], data[9]};
        if (command == Begin && milliseconds == 0)
        {
            Replay::GhostTrack fresh;
            if (!fresh.AppendMilliseconds(0, pose)) return failed;
            track = std::move(fresh);
            return ok;
        }
        if (command != Append || !track.Duration()) return invalid;
        return track.AppendMilliseconds(static_cast<std::uint32_t>(milliseconds), pose) ? ok : failed;
    }
    catch (...) { return failed; }
}
} // namespace SagaEngine::Scripting
