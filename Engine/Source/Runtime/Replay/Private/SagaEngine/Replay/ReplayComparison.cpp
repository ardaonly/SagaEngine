// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Replay/ReplayComparison.h"
#include "SagaEngine/Replay/DesyncTimeline.h"

#include "SagaEngine/ECS/Components/EntityStateComponent.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"

#include <charconv>
#include <cmath>
#include <map>
#include <string_view>
#include <tuple>
#include <utility>

namespace SagaEngine::Replay
{
namespace
{
using Field = DifferenceField;
using Status = ComparisonStatus;

template<class T>
std::string Number(T value)
{
    char text[64];
    const auto result = std::to_chars(text, text + sizeof(text), value);
    return {text, result.ptr};
}

std::string Vector(Math::Vec3 v)
{
    return Number(v.x) + ", " + Number(v.y) + ", " + Number(v.z);
}

std::string Rotation(Math::Quat q)
{
    return Vector({q.x, q.y, q.z}) + ", " + Number(q.w);
}

std::string Value(const NetValue* item)
{
    if (!item) return "<missing>";
    if (auto* v = std::get_if<bool>(&item->value)) return *v ? "true" : "false";
    if (auto* v = std::get_if<std::int32_t>(&item->value)) return "int " + Number(*v);
    if (auto* v = std::get_if<double>(&item->value)) return "double " + Number(*v);
    return "string " + std::get<std::string>(item->value);
}

bool Close(Math::Vec3 a, Math::Vec3 b, double tolerance)
{
    return std::abs(double(a.x) - b.x) <= tolerance && std::abs(double(a.y) - b.y) <= tolerance &&
           std::abs(double(a.z) - b.z) <= tolerance;
}

bool Close(Math::Quat a, Math::Quat b, double tolerance)
{
    // q and -q represent the same rotation.
    const auto matches = [&](float sign)
    {
        return Close(Math::Vec3{a.x, a.y, a.z}, Math::Vec3{sign * b.x, sign * b.y, sign * b.z}, tolerance) &&
               std::abs(double(a.w) - sign * b.w) <= tolerance;
    };
    return matches(1) || matches(-1);
}

struct PairReport
{
    ReplayComparison& report;
    std::uint32_t tickA, tickB;
    double tolerance;

    void Add(std::uint64_t entity, Field field, std::string a, std::string b,
             std::string_view behavior = {}, std::string_view key = {}) const
    {
        ++report.differences;
        if (report.details.size() < ReplayComparison::kMaxDetails)
            report.details.push_back({tickA, tickB, entity, field, std::string(behavior),
                                      std::string(key), std::move(a), std::move(b)});
    }

    bool Actor(const ECS::WorldState& a, const NetOwner& left,
               const ECS::WorldState& b, const NetOwner& right) const
    {
        const auto ha = a.Resolve(left.key.id), hb = b.Resolve(right.key.id);
        if (!ha.IsValid() || !hb.IsValid() || ha.version != left.key.version || hb.version != right.key.version)
            return false;
        const auto entity = left.entity;
        const auto* ta = a.GetComponent<ECS::TransformComponent>(ha);
        const auto* tb = b.GetComponent<ECS::TransformComponent>(hb);
        if (ta && tb)
        {
            const auto& x = ta->transform;
            const auto& y = tb->transform;
            if (!Close(x.position, y.position, tolerance))
                Add(entity, Field::Position, Vector(x.position), Vector(y.position));
            if (!Close(x.rotation, y.rotation, tolerance))
                Add(entity, Field::Rotation, Rotation(x.rotation), Rotation(y.rotation));
            if (!Close(x.scale, y.scale, tolerance))
                Add(entity, Field::Scale, Vector(x.scale), Vector(y.scale));
        }
        else if (ta || tb)
            Add(entity, Field::Transform, ta ? "present" : "<missing>", tb ? "present" : "<missing>");

        const auto* sa = a.GetComponent<ECS::EntityStateComponent>(ha);
        const auto* sb = b.GetComponent<ECS::EntityStateComponent>(hb);
        const auto flag = [&](Field field, bool ECS::EntityStateComponent::*member)
        {
            if (sa && sb && sa->*member == sb->*member) return;
            const auto text = [member](const auto* state)
            {
                return state ? (state->*member ? "true" : "false") : "<missing>";
            };
            if (sa || sb) Add(entity, field, text(sa), text(sb));
        };
        flag(Field::Active, &ECS::EntityStateComponent::active);
        flag(Field::Visible, &ECS::EntityStateComponent::visible);
        return true;
    }

    Status Compare(const MultiplayerRecording& a, const MultiplayerRecording& b) const
    {
        const auto& left = *a.At(tickA);
        const auto& right = *b.At(tickB);
        std::map<std::uint32_t, unsigned> roster;
        for (auto id : left.players) roster[id] |= 1;
        for (auto id : right.players) roster[id] |= 2;
        for (auto [id, mask] : roster)
            if (mask != 3) Add(0, Field::Player, mask == 1 ? "present" : "<missing>",
                               mask == 2 ? "present" : "<missing>", {}, Number(id));

        std::map<std::uint64_t, std::pair<const NetOwner*, const NetOwner*>> owners;
        for (const auto& item : left.owners)
            if (std::exchange(owners[item.entity].first, &item)) return Status::AmbiguousKey;
        for (const auto& item : right.owners)
            if (std::exchange(owners[item.entity].second, &item)) return Status::AmbiguousKey;

        // Resolve each side in its own world, only when an actor exists in both.
        std::optional<ECS::WorldState> worldA, worldB;
        for (const auto& [entity, pair] : owners)
        {
            const auto [x, y] = pair;
            if (!x || !y || x->player != y->player)
                Add(entity, Field::Owner, x ? Number(x->player) : "<not recorded>", y ? Number(y->player) : "<not recorded>");
            if (!x || !y) continue;
            if (!worldA)
            {
                worldA = a.Worlds().Restore(tickA);
                worldB = b.Worlds().Restore(tickB);
                if (!worldA || !worldB) return Status::InvalidWorld;
            }
            if (!Actor(*worldA, *x, *worldB, *y)) return Status::InvalidWorld;
        }

        using Key = std::tuple<std::uint64_t, std::string_view, std::string_view>;
        std::map<Key, std::pair<const NetValue*, const NetValue*>> values;
        for (const auto& item : left.state)
            if (std::exchange(values[{item.entity, item.behavior, item.key}].first, &item))
                return Status::AmbiguousKey;
        for (const auto& item : right.state)
            if (std::exchange(values[{item.entity, item.behavior, item.key}].second, &item))
                return Status::AmbiguousKey;
        for (const auto& [key, pair] : values)
        {
            const auto [x, y] = pair;
            if (x && y && x->value == y->value) continue;
            const auto& [entity, behavior, name] = key;
            Add(entity, Field::SharedValue, Value(x), Value(y), behavior, name);
        }
        return Status::Ok;
    }
};
} // namespace

const char* DifferenceFieldName(DifferenceField field) noexcept
{
    switch (field)
    {
    case DifferenceField::Player: return "Player";
    case DifferenceField::Owner: return "Owner";
    case DifferenceField::Transform: return "Transform";
    case DifferenceField::Position: return "Position";
    case DifferenceField::Rotation: return "Rotation";
    case DifferenceField::Scale: return "Scale";
    case DifferenceField::Active: return "Active";
    case DifferenceField::Visible: return "Visible";
    case DifferenceField::SharedValue: return "SharedValue";
    }
    return "Unknown";
}

namespace
{
ReplayComparison CompareImpl(const MultiplayerRecording& a, const MultiplayerRecording& b,
                             ReplayAlignment alignment, DesyncTimeline* timeline)
{
    const auto& x = a.Worlds();
    const auto& y = b.Worlds();
    if (!x.FrameCount() || !y.FrameCount()) return {};
    if (a.GameIdentity() != b.GameIdentity()) return {Status::DifferentGame};
    if (x.Rate() != y.Rate()) return {Status::DifferentRate};
    if ((a.At(*x.TickAt(0))->localPlayer == 0) == (b.At(*y.TickAt(0))->localPlayer == 0))
        return {Status::SameRole};
    if (!x.CheckpointAtOrBefore(alignment.tickA) || !y.CheckpointAtOrBefore(alignment.tickB) ||
        !std::isfinite(alignment.transformTolerance) || alignment.transformTolerance < 0)
        return {Status::InvalidAlignment};

    ReplayComparison report;
    const auto offset = std::int64_t{alignment.tickB} - alignment.tickA;
    std::size_t i = 0, j = 0;
    while (i < x.FrameCount() && j < y.FrameCount())
    {
        const auto tickA = *x.TickAt(i), tickB = *y.TickAt(j);
        const auto target = std::int64_t{tickA} + offset;
        // Both cursors are still in range. Until the opposite cursor has
        // advanced once, an unmatched frame precedes the shared window.
        if (target < tickB)
        {
            if (timeline && j != 0 && !timeline->Record(tickA, ReplayTickOutcome::MissingSample))
                return {Status::InvalidWorld};
            ++i;
            continue;
        }
        if (target > tickB)
        {
            // With a previous A frame, the mapped tick is strictly between
            // that frame and tickA. Keep the offset signed until conversion.
            if (timeline && i != 0 &&
                !timeline->Record(static_cast<std::uint64_t>(std::int64_t{tickB} - offset),
                                  ReplayTickOutcome::MissingSample))
                return {Status::InvalidWorld};
            ++j;
            continue;
        }

        const auto before = report.differences;
        const PairReport pair{report, tickA, tickB, alignment.transformTolerance};
        const auto status = pair.Compare(a, b);
        if (status != Status::Ok) return {status};
        const bool diverged = before != report.differences;
        if (diverged) ++report.differingSnapshots;
        if (timeline && !timeline->Record(tickA, diverged ? ReplayTickOutcome::Diverged
                                                         : ReplayTickOutcome::Match))
            return {Status::InvalidWorld};
        ++report.paired;
        ++i;
        ++j;
    }
    report.skippedA = x.FrameCount() - report.paired;
    report.skippedB = y.FrameCount() - report.paired;
    report.status = report.paired ? Status::Ok : Status::NoCommonSnapshots;
    return report;
}
} // namespace

ReplayComparison CompareRecordings(const MultiplayerRecording& a, const MultiplayerRecording& b,
                                   ReplayAlignment alignment)
{
    return CompareImpl(a, b, alignment, nullptr);
}

ReplayTimelineReport CompareRecordingsWithTimeline(const MultiplayerRecording& a,
                                                   const MultiplayerRecording& b,
                                                   ReplayAlignment alignment,
                                                   std::uint64_t maxTickStep)
{
    DesyncTimeline timeline(maxTickStep);
    auto comparison = CompareImpl(a, b, alignment, &timeline);
    if (comparison.status != Status::Ok) timeline.Reset();
    return {std::move(comparison), std::move(timeline)};
}
} // namespace SagaEngine::Replay
