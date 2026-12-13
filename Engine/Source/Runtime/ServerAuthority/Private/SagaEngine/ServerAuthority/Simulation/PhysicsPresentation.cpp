// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/ServerAuthority/Simulation/PhysicsPresentation.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace SagaEngine::ServerAuthority::Simulation
{
PhysicsPresentation::PhysicsPresentation(PresentationConfig config) : m_config(config)
{
    const auto duration = [](double t) { return std::isfinite(t) && t >= 0; };
    if (!config.tickRateHz || !duration(config.delayTicks) || config.delayTicks > 31 ||
        !duration(config.extrapolateTicks) || config.extrapolateTicks > config.tickRateHz ||
        !duration(config.correctionTicks) || !std::isfinite(config.snapDistance) ||
        config.snapDistance <= 0)
        throw std::invalid_argument("Invalid physics presentation settings");
}

bool PhysicsPresentation::Push(ECS::EntityKey entity, std::uint64_t tick,
    const Math::Transform& transform, const ReplicatedBody& body, const ReplicatedMotion& motion)
{
    const float norm = transform.rotation.Dot(transform.rotation);
    if (!tick || entity.id == ECS::INVALID_ENTITY_ID || !body.generation ||
        !transform.position.IsFinite() || !transform.scale.IsFinite() ||
        !std::isfinite(norm) || norm < 1e-12f ||
        !motion.linear.IsFinite() || !motion.angular.IsFinite()) return false;

    const double time = static_cast<double>(tick);
    auto& track = m_tracks[entity.id];
    if (track.count && time <= track.Back().tick) return false;
    const bool reset = !track.count || track.version != entity.version ||
        track.generation != body.generation || track.motion.teleportSerial != motion.teleportSerial ||
        track.type != body.type ||
        track.Back().pose.position.DistanceTo(transform.position) > m_config.snapDistance;
    if (reset)
    {
        track.count = track.head = 0;
        track.shown.reset();
        track.correcting = false;
    }

    const bool overshot = track.shown && track.shown->renderTick > track.Back().tick;
    const bool stationary = motion.asleep ||
        (motion.linear.LengthSq() == 0 && motion.angular.LengthSq() == 0);
    track.frames[track.head] = {time, transform, stationary};
    track.frames[track.head].pose.rotation = transform.rotation.Normalized();
    track.head = (track.head + 1) % track.frames.size();
    track.count = std::min(track.count + 1, track.frames.size());
    track.version = entity.version;
    track.generation = body.generation;
    track.type = body.type;
    track.motion = motion;

    // Reconcile from what was actually shown. Do not start a new decay for
    // every packet while playback is still between two known samples.
    if (overshot && m_config.correctionTicks > 0)
    {
        const auto& shown = *track.shown;
        const auto revised = Evaluate(track, shown.renderTick).transform;
        track.offset = shown.transform.position - revised.position;
        track.rotationOffset = (shown.transform.rotation * revised.rotation.Conjugate()).Normalized();
        track.correctionStart = shown.renderTick;
        track.correcting = track.offset.Length() < m_config.snapDistance;
    }
    return true;
}

PresentedPose PhysicsPresentation::Evaluate(const Track& track, double tick) const
{
    const auto& latest = track.Back();
    PresentedPose result{latest.pose, PoseMode::Held, tick};
    if (tick <= latest.tick)
    {
        for (std::size_t n = 1; n < track.count; ++n)
        {
            const auto& before = track.Back(n);
            if (before.tick > tick) continue;
            const auto& after = track.Back(n - 1);
            // Sparse replication sends no intermediate frames while at rest.
            // Keep the original sleep frame intact for older render times.
            const double start = before.stationary ? std::max(before.tick, after.tick - 1) : before.tick;
            if (tick < start)
            {
                result.transform = before.pose;
                return result;
            }
            const float t = static_cast<float>((tick - start) / (after.tick - start));
            result.transform = before.pose.Slerp(after.pose, t);
            result.mode = PoseMode::Interpolated;
            return result;
        }
        result.transform = track.Back(track.count - 1).pose;
        return result;
    }
    if (latest.stationary || track.type == Physics::BodyType::Static ||
        m_config.extrapolateTicks == 0) return result;

    const double ahead = tick - latest.tick;
    const float dt = static_cast<float>(std::min(ahead, m_config.extrapolateTicks) / m_config.tickRateHz);
    result.mode = ahead > m_config.extrapolateTicks ? PoseMode::Capped : PoseMode::Extrapolated;
    const auto position = latest.pose.position + track.motion.linear * dt;
    if (position.IsFinite()) result.transform.position = position;
    const auto omega = track.motion.angular;
    const float speed = omega.Length();
    if (std::isfinite(speed) && speed > 1e-6f)
    {
        // Solver angular velocity is in world space.
        const auto delta = Math::Quat::FromAxisAngle(omega * (1.f / speed), speed * dt);
        result.transform.rotation = (delta * latest.pose.rotation).Normalized();
    }
    return result;
}

std::optional<PresentedPose> PhysicsPresentation::Sample(ECS::EntityId id, double serverTick)
{
    const auto it = m_tracks.find(id);
    if (it == m_tracks.end() || !std::isfinite(serverTick) || serverTick < 0) return {};
    auto& track = it->second;
    double tick = serverTick - m_config.delayTicks;
    if (track.shown) tick = std::max(tick, track.shown->renderTick);
    auto result = Evaluate(track, tick);
    if (track.correcting)
    {
        const double elapsed = tick - track.correctionStart;
        if (elapsed >= m_config.correctionTicks) track.correcting = false;
        else
        {
            const float weight = static_cast<float>(1 - elapsed / m_config.correctionTicks);
            const auto residual = track.offset * weight;
            result.transform.position += residual;
            result.correction = residual.Length();
            const auto q = Math::Quat::Identity().Slerp(track.rotationOffset, weight);
            result.transform.rotation = (q * result.transform.rotation).Normalized();
        }
    }
    track.shown = result;
    return result;
}
} // namespace SagaEngine::ServerAuthority::Simulation
