// SPDX-License-Identifier: MPL-2.0

#include "RuntimeCameraRig.h"

#include "RuntimePhysicsSession.h"
#include "RuntimeScriptSession.h"

#include <algorithm>
#include <cmath>

namespace SagaRuntimeApp
{
namespace
{
using Vec3 = SagaEngine::Math::Vec3;
using Quat = SagaEngine::Math::Quat;
using Setting = SagaEngine::Scripting::ScriptCameraSetting;

constexpr float kDegrees = 3.14159265358979323846f / 180.0f;
/// A target that gets further than this in one frame was moved, not walking:
/// the camera goes with it at once, as after a respawn.
constexpr float kTeleport = 12.0f;
/// Third person keeps this much room around the camera, so a wall it stands
/// against is not cut open by the view.
constexpr float kRoom = 0.2f;
constexpr float kClosest = 0.3f;
/// How long a look takes to turn there, and to turn back.
constexpr float kLookSeconds = 0.35f;
/// How long the camera takes to take one more thing in, or to let go of it.
constexpr float kKeepSeconds = 0.6f;
constexpr std::size_t kMostKept = 16;

/// The share of the way an easing of `time` seconds goes in `seconds`, the
/// same at any frame rate.
[[nodiscard]] float Share(const float seconds, const float time) noexcept
{
    return time <= 0.0f ? 1.0f : 1.0f - std::exp(-seconds / time);
}

[[nodiscard]] float Smooth(const float t) noexcept
{
    const float x = std::clamp(t, 0.0f, 1.0f);
    return x * x * (3.0f - 2.0f * x);
}

[[nodiscard]] Vec3 Between(const Vec3& a, const Vec3& b, const float t) noexcept { return a + (b - a) * t; }

[[nodiscard]] float Length(const Vec3& v) noexcept { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }

/// Turned `yaw` around up, then tilted `pitch` up, in degrees.
[[nodiscard]] Quat Facing(const float yaw, const float pitch) noexcept
{
    return Quat::FromAxisAngle({0.0f, 1.0f, 0.0f}, yaw * kDegrees) *
        Quat::FromAxisAngle({1.0f, 0.0f, 0.0f}, pitch * kDegrees);
}

/// Looks along `direction` with the horizon level.
[[nodiscard]] Quat Toward(const Vec3& direction) noexcept
{
    const float length = Length(direction);
    return Facing(std::atan2(-direction.x, -direction.z) / kDegrees,
                  std::asin(std::clamp(direction.y / length, -1.0f, 1.0f)) / kDegrees);
}

/// Between -1 and 1 and never still; each phase wanders on its own.
[[nodiscard]] float Wander(const float time, const float phase) noexcept
{
    return 0.6f * std::sin(time * 47.0f + phase * 2.1f) + 0.4f * std::sin(time * 83.0f + phase * 5.3f);
}
} // namespace

void RuntimeCameraRig::Reset() noexcept
{
    const bool reduced = reducedMotion_;
    *this = RuntimeCameraRig{};
    reducedMotion_ = reduced;
}

void RuntimeCameraRig::Begin(const Mode mode, const Entity entity) noexcept
{
    // A behavior may ask in every frame; only a change starts over.
    if (mode_ == mode && target_.value == entity.value) return;
    // Following another object the same way goes over to it and keeps the
    // distance, as when a new copy takes the place of a lost player.
    started_ = started_ && mode_ == mode;
    mode_ = mode;
    target_ = entity;
}

bool RuntimeCameraRig::Keep(const Entity entity, const bool wanted)
{
    if (!entity.IsValid()) return false;
    const auto known = std::find_if(kept_.begin(), kept_.end(),
        [entity](const Kept& kept) { return kept.entity.value == entity.value; });
    if (known != kept_.end())
    {
        known->wanted = wanted;
        return true;
    }
    if (!wanted) return true;
    if (kept_.size() >= kMostKept) return false;
    kept_.push_back({entity});
    return true;
}

bool RuntimeCameraRig::Command(const Operation operation, const Entity entity,
    const std::array<float, 4>& values, std::array<float, 4>& result)
{
    bool done = true;
    const auto change = [this, entity](const Mode mode, const float yaw, const float pitch)
    {
        if (mode_ == mode && target_.value == entity.value) return;
        Begin(mode, entity);
        yaw_ = yaw;
        pitch_ = std::clamp(pitch, pitchMin_, pitchMax_);
    };
    switch (operation)
    {
    case Operation::Follow: done = entity.IsValid(); if (done) Begin(Mode::Follow, entity); break;
    case Operation::ThirdPerson:
        done = entity.IsValid() && values[0] > 0.0f;
        if (!done) break;
        change(Mode::ThirdPerson, values[2], -15.0f);
        distance_ = std::clamp(values[0], kClosest, 1000.0f);
        height_ = values[1];
        break;
    case Operation::FirstPerson:
        done = entity.IsValid();
        if (!done) break;
        change(Mode::FirstPerson, values[2], 0.0f);
        height_ = values[1];
        break;
    case Operation::Stop: mode_ = Mode::Free; target_ = {}; started_ = false; break;
    case Operation::Shake: Shake(values[0], values[1]); break;
    case Operation::Zoom:
    {
        done = values[0] > 0.0f;
        const float goal = std::clamp(values[0], 0.1f, 20.0f);
        if (!done || goal == zoomTo_) break;
        zoomFrom_ = zoom_;
        zoomTo_ = goal;
        zoomLength_ = std::max(values[1], 0.0f);
        zoomPassed_ = 0.0f;
        break;
    }
    case Operation::LookAt:
        done = entity.IsValid() && values[0] > 0.0f;
        if (!done) break;
        look_ = entity;
        lookLeft_ = values[0];
        break;
    case Operation::Turn: Turn(values[0], values[1]); break;
    case Operation::Set: done = Tune(static_cast<int>(values[0]), values[1], values[2]); break;
    case Operation::Read: break;
    case Operation::Keep: done = Keep(entity, values[0] != 0.0f); break;
    }
    if (done) inUse_ = true;
    result = {yaw_, pitch_, static_cast<float>(mode_), zoom_};
    return done;
}

void RuntimeCameraRig::Shake(const float strength, const float seconds) noexcept
{
    const float wanted = std::clamp(strength, 0.0f, 1.0f);
    if (wanted <= 0.0f || seconds <= 0.0f) return;
    // A weak shake does not calm a strong one that still runs.
    const float left = shakeLength_ > 0.0f ? shakeLeft_ / shakeLength_ : 0.0f;
    if (wanted < shakeStrength_ * left * left) return;
    shakeStrength_ = wanted;
    shakeLength_ = shakeLeft_ = std::min(seconds, 60.0f);
}

void RuntimeCameraRig::Turn(const float yaw, const float pitch) noexcept
{
    yaw_ = std::remainder(yaw_ + yaw, 360.0f);
    pitch_ = std::clamp(pitch_ + pitch, pitchMin_, pitchMax_);
}

bool RuntimeCameraRig::Tune(const int setting, const float value, const float other) noexcept
{
    switch (static_cast<Setting>(setting))
    {
    case Setting::Smoothing: smoothing_ = std::clamp(value, 0.0f, 10.0f); return true;
    case Setting::DeadZone: deadZone_ = std::clamp(value, 0.0f, 1000.0f); return true;
    case Setting::FieldOfView:
        fieldOfView_ = value <= 0.0f ? 0.0f : std::clamp(value, 5.0f, 150.0f);
        return true;
    case Setting::PitchLimits:
        if (value > other) return false;
        pitchMin_ = std::clamp(value, -89.0f, 89.0f);
        pitchMax_ = std::clamp(other, -89.0f, 89.0f);
        pitch_ = std::clamp(pitch_, pitchMin_, pitchMax_);
        return true;
    case Setting::Collision: collide_ = value != 0.0f; return true;
    case Setting::CollisionLayers:
        // Two halves of 16 bits, which a float carries exactly.
        if (value < 0.0f || value > 65535.0f || other < 0.0f || other > 65535.0f) return false;
        layers_ = static_cast<std::uint32_t>(value) | static_cast<std::uint32_t>(other) << 16u;
        return true;
    case Setting::BoundsX:
    case Setting::BoundsY:
    case Setting::BoundsZ:
        if (value > other) return false;
        if (!bounds_) bounds_.emplace();
        (*bounds_)[static_cast<std::size_t>(setting - static_cast<int>(Setting::BoundsX))] = {value, other};
        return true;
    case Setting::NoBounds: bounds_.reset(); return true;
    case Setting::Framing:
        margin_ = std::clamp(value, 0.0f, 0.4f);
        farthest_ = std::clamp(other, 1.0f, 100.0f);
        return true;
    }
    return false;
}

float RuntimeCameraRig::FreeDistance(const Vec3& pivot, const Quat& rotation, const CastRay& cast) const
{
    if (!collide_ || !cast) return distance_;
    const auto back = rotation.Rotate({0.0f, 0.0f, 1.0f});
    const auto right = rotation.Rotate({1.0f, 0.0f, 0.0f}) * kRoom;
    const auto up = rotation.Rotate({0.0f, 1.0f, 0.0f}) * kRoom;
    const std::array<Vec3, 5> corners{Vec3{}, right + up, right - up, up - right, Vec3{} - right - up};
    float free = distance_;
    for (const auto& corner : corners)
    {
        const auto ray = back * (distance_ + kRoom) + corner;
        const float length = Length(ray);
        if (const auto hit = cast(pivot, ray * (1.0f / length), length, target_, layers_))
            free = std::min(free, *hit / length * (distance_ + kRoom) - kRoom);
    }
    return std::max(free, std::min(kClosest, distance_));
}

float RuntimeCameraRig::TanHalfFov(const Lens& lens) const noexcept
{
    return (fieldOfView_ > 0.0f ? std::tan(fieldOfView_ * 0.5f * kDegrees) : lens.tanHalfFov) / zoom_;
}

/// The middle of everything the camera keeps in view. Something new joins
/// in little by little, so the picture never jumps to make room for it.
RuntimeCameraRig::Vec3 RuntimeCameraRig::Middle(const Vec3& target, const bool flat, const bool first,
    const float seconds, const Locate& locate)
{
    keptWeight_ = 0.0f;
    Vec3 low = target, high = target;
    for (auto& kept : kept_)
    {
        const auto at = locate(kept.entity);
        if (at) kept.point = *at;
        // What is gone for good is let go like what a script let go of.
        else kept.wanted = false;
        kept.weight = !kept.wanted ? std::max(kept.weight - seconds / kKeepSeconds, 0.0f)
            : first ? 1.0f : std::min(kept.weight + seconds / kKeepSeconds, 1.0f);
        const float share = Smooth(kept.weight);
        keptWeight_ = std::max(keptWeight_, share);
        const auto point = Between(target, kept.point, share);
        low = {std::min(low.x, point.x), std::min(low.y, point.y), std::min(low.z, point.z)};
        high = {std::max(high.x, point.x), std::max(high.y, point.y), std::max(high.z, point.z)};
    }
    std::erase_if(kept_, [](const Kept& kept) { return !kept.wanted && kept.weight <= 0.0f; });
    if (kept_.empty()) return target;
    auto middle = Between(low, high, 0.5f);
    if (flat) middle.z = target.z;
    return middle;
}

/// Backs away from `position`, or shows more without perspective, until
/// everything kept fits with the margin around it.
RuntimeCameraRig::Vec3 RuntimeCameraRig::Framed(Vec3 position, const Quat& rotation, const Vec3& target,
    const Lens& lens, const bool jumped, const float seconds)
{
    if (kept_.empty())
    {
        spread_ = 1.0f;
        return position;
    }
    const auto right = rotation.Rotate({1.0f, 0.0f, 0.0f});
    const auto up = rotation.Rotate({0.0f, 1.0f, 0.0f});
    const auto ahead = rotation.Rotate({0.0f, 0.0f, -1.0f});
    const float room = 1.0f - 2.0f * margin_;
    const float tan = TanHalfFov(lens);
    // How far in front of the camera what it follows is.
    const float depth = std::max(-offset_.Dot(ahead), 0.1f);
    float wanted = 1.0f;
    const auto fit = [&](const Vec3& point)
    {
        const auto way = point - position;
        // The share of half the view's height this point needs.
        const float reach = std::max(std::abs(way.Dot(right)) / lens.aspect, std::abs(way.Dot(up))) / room;
        wanted = std::max(wanted, lens.halfHeight > 0.0f ? reach * zoom_ / lens.halfHeight
            : 1.0f + (reach / tan - way.Dot(ahead)) / depth);
    };
    fit(target);
    for (const auto& kept : kept_) fit(Between(target, kept.point, Smooth(kept.weight)));
    wanted = 1.0f + (std::min(wanted, farthest_) - 1.0f) * keptWeight_;
    spread_ = jumped ? wanted : spread_ + (wanted - spread_) * Share(seconds, 0.1f);
    if (lens.halfHeight <= 0.0f) position = position - ahead * ((spread_ - 1.0f) * depth);
    return HoldTarget(position, rotation, target, lens);
}

/// When not everything fits, what the camera follows is what stays in view.
RuntimeCameraRig::Vec3 RuntimeCameraRig::HoldTarget(const Vec3& position, const Quat& rotation,
    const Vec3& target, const Lens& lens) const noexcept
{
    if (kept_.empty()) return position;
    const auto right = rotation.Rotate({1.0f, 0.0f, 0.0f});
    const auto up = rotation.Rotate({0.0f, 1.0f, 0.0f});
    const auto way = target - position;
    const float half = (1.0f - 2.0f * margin_) * (lens.halfHeight > 0.0f ? lens.halfHeight * spread_ / zoom_
        : std::max(way.Dot(rotation.Rotate({0.0f, 0.0f, -1.0f})), 0.0f) * TanHalfFov(lens));
    const float x = way.Dot(right), y = way.Dot(up);
    return position + (right * (x - std::clamp(x, -half * lens.aspect, half * lens.aspect)) +
        up * (y - std::clamp(y, -half, half))) * keptWeight_;
}

/// Inside the bounds: the camera itself in 3D, all of what it shows in 2D.
RuntimeCameraRig::Vec3 RuntimeCameraRig::Inside(Vec3 position, const bool flat, const Lens& lens) const noexcept
{
    if (!bounds_) return position;
    const auto within = [](const float value, const Range& range, const float half)
    {
        const float low = range.low + half, high = range.high - half;
        // A view wider than the bounds sits in their middle.
        return low > high ? (low + high) * 0.5f : std::clamp(value, low, high);
    };
    const float half = flat ? lens.halfHeight * spread_ / zoom_ : 0.0f;
    position.x = within(position.x, (*bounds_)[0], half * lens.aspect);
    position.y = within(position.y, (*bounds_)[1], half);
    if (!flat) position.z = within(position.z, (*bounds_)[2], 0.0f);
    return position;
}

RuntimeCameraRig::Pose RuntimeCameraRig::Place(const Pose& camera, const bool flat, const Lens& lens,
    const float seconds,
    const Locate& locate, const CastRay& cast)
{
    targetPoint_.reset();
    if (flat || mode_ == Mode::Free || mode_ == Mode::Follow)
    {
        // Walking where the camera looks asks for the way the scene turned it.
        const auto ahead = camera.rotation.Rotate({0.0f, 0.0f, -1.0f});
        if (std::abs(ahead.x) + std::abs(ahead.z) > 1e-3f) yaw_ = std::atan2(-ahead.x, -ahead.z) / kDegrees;
    }
    if (mode_ == Mode::Free) return camera;
    const auto target = locate(target_);
    // What it followed is gone: the camera waits where it is.
    if (!target) return camera;
    const bool first = !started_;
    const bool jumped = first || Length(*target - lastTarget_) > kTeleport;
    lastTarget_ = *target;
    // A 2D camera looks straight at its plane, so every way of following is the plain one.
    const auto mode = flat ? Mode::Follow : mode_;
    const auto middle = mode == Mode::Follow ? Middle(*target, flat, first, seconds, locate) : *target;
    if (mode != Mode::Follow) spread_ = 1.0f;
    targetPoint_ = middle;
    if (jumped)
    {
        anchor_ = eased_ = middle;
        view_.cut = !first;
    }
    else
    {
        const auto away = middle - anchor_;
        const float distance = Length(away);
        if (distance > deadZone_) anchor_ = anchor_ + away * ((distance - deadZone_) / distance);
    }
    const float smoothing = smoothing_ >= 0.0f ? smoothing_
        : mode == Mode::Follow ? 0.12f : mode == Mode::ThirdPerson ? 0.05f : 0.0f;
    eased_ = Between(eased_, anchor_, Share(seconds, smoothing));
    started_ = true;

    Pose pose = camera;
    if (mode == Mode::Follow)
    {
        if (first) offset_ = camera.position - *target;
        if (lens.offset) offset_ = {lens.offset->x, lens.offset->y, offset_.z};
        pose.position = Inside(Framed(eased_ + offset_, pose.rotation, *target, lens, jumped, seconds), flat, lens);
        // A scene's own Camera 2D eases by itself, so it gets the middle as it is.
        if (flat) targetPoint_ = HoldTarget(middle + offset_, pose.rotation, *target, lens) - offset_;
        return pose;
    }
    pose.rotation = Facing(yaw_, pitch_);
    const auto pivot = eased_ + Vec3{0.0f, height_, 0.0f};
    if (mode == Mode::FirstPerson)
    {
        pose.position = pivot;
        return pose;
    }
    // In at once when something stands between, back out gently after it.
    const auto back = pose.rotation.Rotate({0.0f, 0.0f, 1.0f});
    float free = FreeDistance(pivot, pose.rotation, cast);
    if (bounds_)
    {
        // The bounds stop it like walls do.
        const std::array<float, 3> from{pivot.x, pivot.y, pivot.z}, way{back.x, back.y, back.z};
        for (std::size_t axis = 0; axis < way.size(); ++axis)
        {
            const auto& range = (*bounds_)[axis];
            if (std::abs(way[axis]) < 1e-4f || from[axis] < range.low || from[axis] > range.high) continue;
            free = std::min(free, ((way[axis] > 0.0f ? range.high : range.low) - from[axis]) / way[axis]);
        }
        free = std::max(free, std::min(kClosest, distance_));
    }
    reach_ = jumped || free < reach_ ? free : reach_ + (free - reach_) * Share(seconds, 0.25f);
    pose.position = pivot + back * reach_;
    return pose;
}

void RuntimeCameraRig::AdvanceZoom(const float seconds) noexcept
{
    if (zoom_ == zoomTo_) return;
    zoomPassed_ += seconds;
    zoom_ = zoomPassed_ >= zoomLength_ ? zoomTo_
        : zoomFrom_ + (zoomTo_ - zoomFrom_) * Smooth(zoomPassed_ / zoomLength_);
}

void RuntimeCameraRig::AdvanceShake(const bool flat, const float seconds) noexcept
{
    view_.shakeMove = {};
    view_.shakeTurn = Quat::Identity();
    if (shakeLeft_ <= 0.0f) return;
    const float left = shakeLeft_ / shakeLength_;
    const float level = reducedMotion_ ? 0.0f : shakeStrength_ * left * left;
    shakeClock_ += seconds;
    shakeLeft_ = std::max(shakeLeft_ - seconds, 0.0f);
    if (shakeLeft_ <= 0.0f) shakeStrength_ = 0.0f;
    if (level <= 0.0f) return;
    const auto wander = [this, level](const float phase, const float size)
    { return Wander(shakeClock_, phase) * size * level; };
    const auto roll = Quat::FromAxisAngle({0.0f, 0.0f, 1.0f}, wander(3.0f, flat ? 1.5f : 2.5f) * kDegrees);
    if (flat)
    {
        view_.shakeMove = {wander(1.0f, 0.06f), wander(2.0f, 0.06f), 0.0f};
        view_.shakeTurn = roll;
        return;
    }
    view_.shakeMove = {wander(4.0f, 0.15f), wander(5.0f, 0.15f), 0.0f};
    view_.shakeTurn = Facing(wander(1.0f, 3.0f), wander(2.0f, 3.0f)) * roll;
}

void RuntimeCameraRig::AdvanceLook(const bool flat, const float seconds, const Locate& locate)
{
    const auto point = lookLeft_ > 0.0f ? locate(look_) : std::nullopt;
    lookLeft_ = std::max(lookLeft_ - seconds, 0.0f);
    if (point)
    {
        // From one thing to another the look moves over instead of jumping.
        lookPoint_ = lookPoint_ && lookWeight_ > 0.0f
            ? Between(*lookPoint_, *point, Share(seconds, 0.12f)) : *point;
        lookWeight_ = std::min(lookWeight_ + seconds / kLookSeconds, 1.0f);
    }
    else
        lookWeight_ = std::max(lookWeight_ - seconds / kLookSeconds, 0.0f);
    if (lookWeight_ <= 0.0f || !lookPoint_) return;
    if (flat)
    {
        view_.pose.position = TowardLook(view_.pose.position);
        return;
    }
    const auto direction = *lookPoint_ - view_.pose.position;
    if (Length(direction) > 0.01f)
        view_.pose.rotation = view_.pose.rotation.Slerp(Toward(direction), Smooth(lookWeight_));
}

void RuntimeCameraRig::Advance(const Pose& camera, const bool flat, const Lens& lens, const double elapsed,
    const Locate& locate, const CastRay& cast)
{
    if (!inUse_) return;
    // A long stall, such as a window being dragged, is not one giant step.
    const float seconds = std::isfinite(elapsed) ? static_cast<float>(std::clamp(elapsed, 0.0, 0.25)) : 0.0f;
    view_.cut = false;
    AdvanceZoom(seconds);
    view_.pose = Place(camera, flat, lens, seconds, locate, cast);
    placed_.reset();
    if (targetPoint_) placed_ = view_.pose;
    AdvanceShake(flat, seconds);
    AdvanceLook(flat, seconds, locate);
    if (flat && targetPoint_) view_.pose.position = Inside(view_.pose.position, flat, lens);
    // With perspective the camera backed away already.
    view_.zoom = lens.halfHeight > 0.0f ? zoom_ / spread_ : zoom_;
    view_.fieldOfView = fieldOfView_;
}

std::optional<Vec3> RuntimeCameraRig::FollowPoint() const noexcept { return targetPoint_; }

Vec3 RuntimeCameraRig::TowardLook(const Vec3& from) const noexcept
{
    if (lookWeight_ <= 0.0f || !lookPoint_) return from;
    auto to = Between(from, *lookPoint_, Smooth(lookWeight_));
    to.z = from.z;
    return to;
}

void AdvanceCamera(RuntimeCameraRig& rig, RuntimeWorld& world, RuntimePhysicsSession& physics,
    const float aspect, const double seconds)
{
    if (!rig.InUse()) return;
    const auto& entities = world.Definitions();
    // The camera that draws: the last live primary one, as in RenderFrame.
    auto index = entities.size();
    while (index > 0 && !(entities[index - 1].primaryCamera && !world.IsDestroyed(index - 1))) --index;
    if (index == 0) return;
    --index;
    const auto transforms = world.WorldTransforms();
    const auto& drawn = entities[index];
    RuntimeCameraRig::Lens lens;
    lens.halfHeight = static_cast<float>(std::max(drawn.orthographicSize, 0.0));
    lens.tanHalfFov = std::tan(static_cast<float>(drawn.verticalFovDegrees) * 0.5f * kDegrees);
    if (std::isfinite(aspect) && aspect > 0.0f) lens.aspect = aspect;
    if (drawn.camera2D && drawn.orthographicSize > 0.0)
        lens.offset = Vec3{static_cast<float>(drawn.camera2D->offset[0]),
            static_cast<float>(drawn.camera2D->offset[1]), 0.0f};
    rig.Advance({transforms[index].position, transforms[index].rotation}, world.TwoDimensional(), lens, seconds,
        [&](const RuntimeCameraRig::Entity entity) -> std::optional<Vec3>
        {
            const auto at = world.IndexOf(entity);
            if (!at || world.IsDestroyed(*at)) return std::nullopt;
            return transforms[*at].position;
        },
        [&](const Vec3& origin, const Vec3& direction, const float length,
            const RuntimeCameraRig::Entity ignore, const std::uint32_t layers) -> std::optional<float>
        {
            const auto hit = physics.RaycastLayers({origin.x, origin.y, origin.z},
                {direction.x, direction.y, direction.z}, length, ignore, layers);
            return hit ? std::optional(hit->distance) : std::nullopt;
        });
    // Sounds are heard from the camera object and scripts read it, so it goes
    // along. One that hangs on another object keeps its place there.
    const auto& placed = rig.Placed();
    const auto handle = RuntimeWorld::HandleAt(index);
    if (!placed || world.Script().Parent(handle).IsValid()) return;
    (void)world.Script().SetPosition(handle, {placed->position.x, placed->position.y, placed->position.z});
    (void)world.Script().SetRotation(handle,
        {placed->rotation.x, placed->rotation.y, placed->rotation.z, placed->rotation.w});
}

} // namespace SagaRuntimeApp
