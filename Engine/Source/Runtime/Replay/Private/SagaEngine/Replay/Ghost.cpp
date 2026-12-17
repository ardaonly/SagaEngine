// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Replay/Ghost.h"

#include "PlaybackTime.h"
#include "SagaEngine/ECS/Components/EntityStateComponent.h"
#include "SagaEngine/ECS/Components/TintComponent.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/ECS/StandardComponents.h"
#include "SagaEngine/Replay/SparseTimeline.h"
#include "SagaEngine/Replay/WorldPlayback.h"

#include <cmath>
#include <utility>

namespace SagaEngine::Replay
{
namespace
{
bool ValidPose(const Math::Transform& pose) noexcept
{
    return pose.position.IsFinite() && pose.scale.IsFinite() &&
           std::abs(pose.rotation.NormSq() - 1.f) <= 1.e-4f;
}
} // namespace

GhostResult GhostTrack::Extract(const WorldRecording& recording, ECS::EntityKey source, float maxBlendDistance)
{
    if (!recording.FrameCount()) return GhostResult::Empty;
    if (!(maxBlendDistance >= 0.f)) return GhostResult::InvalidDistance;
    if (source.id == ECS::INVALID_ENTITY_ID) return GhostResult::MissingSource;

    std::vector<Key> keys;
    keys.reserve(recording.FrameCount());
    bool found = false;
    for (std::size_t i = 0; i < recording.FrameCount(); ++i)
    {
        const auto world = recording.RestoreCheckpoint(i);
        if (!world) return GhostResult::InvalidWorld;
        Key key{*recording.TickAt(i), std::nullopt};
        const auto handle = world->Resolve(source.id);
        if (handle.IsValid() && handle.version == source.version && world->HasComponent<ECS::TransformComponent>(handle))
        {
            found = true;
            const auto* state = world->GetComponent<ECS::EntityStateComponent>(handle);
            if (!state || (state->active && state->visible))
            {
                const auto worldPose = world->WorldTransform(handle);
                if (!worldPose) return GhostResult::InvalidTransform;
                key.pose = worldPose->TryToTransform();
                if (!key.pose) return GhostResult::InvalidTransform;
            }
        }
        AppendKey(keys, key, maxBlendDistance);
    }
    if (!found) return GhostResult::MissingSource;
    keys_ = std::move(keys);
    rate_ = recording.Rate();
    return GhostResult::Ok;
}

void GhostTrack::AppendKey(std::vector<Key>& keys, Key key, float maxBlendDistance)
{
    if (key.pose && !keys.empty() && keys.back().pose)
    {
        const auto distance = keys.back().pose->position.DistanceTo(key.pose->position);
        key.blendFromPrevious = std::isfinite(distance) && distance <= maxBlendDistance;
    }
    keys.push_back(key);
}

bool GhostTrack::AppendMilliseconds(std::uint32_t time, const Math::Transform& pose)
{
    if (!ValidPose(pose) || keys_.size() >= kMaxMotionKeys ||
        (!keys_.empty() && (rate_ != 1000 || time <= keys_.back().tick))) return false;
    AppendKey(keys_, {time, pose}, std::numeric_limits<float>::infinity());
    rate_ = 1000;
    return true;
}

std::uint64_t GhostTrack::Duration() const noexcept
{
    return SparseTimeline<Key, &Key::tick>{keys_}.Duration();
}

std::optional<Math::Transform> GhostTrack::Sample(double tick) const noexcept
{
    if (keys_.empty() || !std::isfinite(tick)) return std::nullopt;
    const auto offset = tick - keys_.front().tick;
    if (offset < 0 || offset >= static_cast<double>(Duration())) return std::nullopt;
    const auto whole = static_cast<std::uint32_t>(offset);
    return SampleOffset(whole, offset - whole);
}

std::optional<Math::Transform> GhostTrack::Sample(const WorldPlayback& player) const noexcept
{
    const auto tick = player.Tick();
    if (!tick || keys_.empty() || player.Recording().Rate() != rate_ || *tick < keys_.front().tick)
        return std::nullopt;
    return SampleOffset(*tick - keys_.front().tick, player.TickFraction());
}

std::optional<Math::Transform> GhostTrack::SampleElapsed(std::chrono::nanoseconds elapsed) const noexcept
{
    if (elapsed.count() < 0 || keys_.empty()) return std::nullopt;
    const auto time = Detail::ToTicks(elapsed, rate_);
    if (time.whole >= Duration()) return std::nullopt;
    return SampleOffset(static_cast<std::uint32_t>(time.whole),
                        static_cast<double>(time.fraction) / Detail::TickPrecision);
}

std::optional<Math::Transform> GhostTrack::SampleOffset(std::uint32_t offset, double fraction) const noexcept
{
    const SparseTimeline<Key, &Key::tick> track{keys_};
    const auto index = track.AtOrBefore(offset);
    if (!index) return std::nullopt;
    const auto& left = keys_[*index].pose;
    const auto next = *index + 1;
    if (!left || next == keys_.size() || !keys_[next].blendFromPrevious) return left;

    const auto start = track.OffsetAt(*index);
    const auto dt = (offset - start) + fraction;
    if (dt == 0) return left;
    const float alpha = static_cast<float>(dt / (track.OffsetAt(next) - start));
    const auto pose = left->Slerp(*keys_[next].pose, alpha);
    return ValidPose(pose) ? pose : left;
}

GhostActor GhostActor::Spawn(ECS::WorldState& presentation)
{
    ECS::EnsureStandardComponentsRegistered();
    const auto handle = presentation.CreateEntity();
    try
    {
        presentation.AddComponent<ECS::TransformComponent>(handle);
        presentation.AddComponent<ECS::EntityStateComponent>(handle, {false, false});
        presentation.AddComponent<ECS::TintComponent>(handle, {{0.3f, 0.85f, 1.f, 0.4f}});
    }
    catch (...)
    {
        (void)presentation.DestroyEntity(handle);
        throw;
    }
    return GhostActor(handle);
}

bool GhostActor::Present(ECS::WorldState& presentation, const std::optional<Math::Transform>& pose) const
{
    if (!presentation.IsValid(handle_) || presentation.Parent(handle_).IsValid()) return false;
    auto* transform = presentation.GetComponent<ECS::TransformComponent>(handle_);
    auto* state = presentation.GetComponent<ECS::EntityStateComponent>(handle_);
    if (!transform || !state || (pose && !ValidPose(*pose))) return false;
    if (pose && transform->transform != *pose)
    {
        transform->transform = *pose;
        transform->MarkAllDirty();
        presentation.MarkModified<ECS::TransformComponent>(handle_);
    }
    const bool shown = pose.has_value();
    if (state->visible != shown || state->active != shown)
    {
        state->active = state->visible = shown;
        presentation.MarkModified<ECS::EntityStateComponent>(handle_);
    }
    return true;
}

bool GhostActor::Despawn(ECS::WorldState& presentation) const
{
    return presentation.DestroyEntity(handle_);
}
} // namespace SagaEngine::Replay
