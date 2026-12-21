// SPDX-License-Identifier: MPL-2.0
#include "SagaEditor/SceneEditing/ObjectBrush.h"
#include "SagaEditor/Gizmos/GizmoPlacement.h"
#include "SagaEditor/Viewport/EditorRenderSceneSnapshot.h"
#include "SagaEngine/Math/MathConstants.h"
#include "PlacementSampling.h"

#include <algorithm>
#include <cmath>
#include <random>
#include <unordered_map>

namespace SagaEditor
{
using SagaEngine::Math::Vec3;
using PlacementDetail::Unit;
using PlacementDetail::Within;

struct ObjectBrush::Stroke
{
    explicit Stroke(BrushSettings options)
        : settings(std::move(options)), grid(settings.spacing),
          positions(settings.seed), palette(settings.seed ^ 0x9e3779b9u) {}

    BrushSettings settings;
    PlacementDetail::PivotGrid grid;
    std::mt19937 positions, palette;
    std::vector<unsigned> cumulative;
    SagaEngine::Math::AffineTransform parent;
    Vec3 origin{}, normal{};
    std::vector<Vec3> points;
    std::vector<std::size_t> choices;
    std::vector<SceneTransformReadModel> copies;
    std::size_t remaining = MaxEntities;
    bool started = false;
    double lastX = 0, lastY = 0, untilNext = 0;
};

ObjectBrush::ObjectBrush(const SceneDocument& scene, std::span<const std::string_view> sources,
                         BrushSettings settings, std::span<const std::string> previousGroups)
    : PropPlacement(scene, sources), stroke_(std::make_unique<Stroke>(std::move(settings)))
{
    if (!Error().empty()) return;
    auto& stroke = *stroke_;
    const auto& s = stroke.settings;
    if (!Within(s.spacing, 0.01, 100000) || !Within(s.radius, 1, 256) ||
        s.samples == 0 || s.samples > 16 || !Within(s.maxSlope, 0, 90) ||
        !Within(s.offset, -10000, 10000) || (s.surface && Is2D()) ||
        (!s.weights.empty() && s.weights.size() != sources.size()))
    {
        RefusePlacement("Invalid brush settings for this scene.");
        return;
    }

    unsigned total = 0;
    for (std::size_t i = 0; i < sources.size(); ++i)
    {
        const auto weight = s.weights.empty() ? 1u : s.weights[i];
        if (weight > 1000) { RefusePlacement("Palette weights must be in [0, 1000]."); return; }
        total += weight;
        stroke.cumulative.push_back(total);
    }
    if (!total) { RefusePlacement("Give at least one prop a positive weight."); return; }
    if (Source().parentEntityId)
        stroke.parent = SceneEntityWorldTransform(scene, *Source().parentEntityId);
    const auto normal = stroke.parent.TryTransformNormal(Is2D() ? Vec3::Back() : Vec3::Up());
    if (!normal) { RefusePlacement("Cannot paint under a singular parent transform."); return; }
    stroke.normal = *normal;
    stroke.origin = SceneEntityWorldTransform(scene, Source().entityId).position;

    if (previousGroups.empty()) return;
    // Read the live children so moving, deleting or undoing a group frees its old space.
    // Only direct children are placement roots. Lights and other descendants are not obstacles.
    std::unordered_map<std::string_view, std::optional<SagaEngine::Math::AffineTransform>> groups;
    for (const auto& id : previousGroups) groups.try_emplace(id);
    for (const auto& entity : scene.Entities())
    {
        if (!entity.parentEntityId || !entity.transform) continue;
        const auto group = groups.find(*entity.parentEntityId);
        if (group == groups.end()) continue;
        auto& world = group->second;
        if (!world) world = SceneEntityWorldTransform(scene, group->first);
        const auto& local = entity.transform->position;
        const auto point = world->TransformPoint({static_cast<float>(local[0]),
            static_cast<float>(local[1]), static_cast<float>(local[2])});
        if (!point.IsFinite() || std::abs(point.x) > 1.e9f || std::abs(point.y) > 1.e9f ||
            std::abs(point.z) > 1.e9f) continue;
        stroke.grid.Add({point.x, Is2D() ? point.y : point.z});
    }
}

ObjectBrush::~ObjectBrush() = default;

std::optional<GizmoSurface> ObjectBrush::OnPlane(const ViewportRay& ray) const
{
    if (!Error().empty() || stroke_->settings.surface) return {};
    const auto distance = IntersectRayPlane(ray, stroke_->origin, stroke_->normal);
    if (!distance || !std::isfinite(*distance) || *distance < 0) return {};
    return GizmoSurface{ray.PointAt(*distance), stroke_->normal};
}

std::span<const Vec3> ObjectBrush::Points() const { return stroke_->points; }
std::span<const std::size_t> ObjectBrush::Choices() const { return stroke_->choices; }
bool ObjectBrush::Full() const { return !stroke_->remaining; }

void ObjectBrush::Trace(float x, float y, const Picker& pick)
{
    if (!Error().empty() || Full() || !pick || !std::isfinite(x) || !std::isfinite(y)) return;
    auto& stroke = *stroke_;
    const double step = std::max(4.0, stroke.settings.radius * 0.5);
    if (!stroke.started)
    {
        stroke.started = true;
        stroke.untilNext = step;
        Dab(x, y, pick);
    }
    else
    {
        // Carry the unconsumed distance across mouse events, including corners.
        const double dx = x - stroke.lastX, dy = y - stroke.lastY;
        const double length = std::hypot(dx, dy);
        unsigned budget = 64;
        while (stroke.untilNext <= length && budget && !Full())
        {
            const auto t = stroke.untilNext / length;
            Dab(static_cast<float>(stroke.lastX + dx * t),
                static_cast<float>(stroke.lastY + dy * t), pick);
            stroke.untilNext += step;
            --budget;
        }
        stroke.untilNext = stroke.untilNext > length ? stroke.untilNext - length : step;
    }
    stroke.lastX = x;
    stroke.lastY = y;
}

void ObjectBrush::Dab(float x, float y, const Picker& pick)
{
    auto& stroke = *stroke_;
    const auto& s = stroke.settings;
    const auto minimumY = std::cos(SagaEngine::Math::DegreesToRadians(s.maxSlope));
    for (unsigned i = 0; i < s.samples && !Full(); ++i)
    {
        // The first sample always paints directly beneath the cursor.
        const double radius = i ? s.radius * std::sqrt(Unit(stroke.positions)) : 0;
        const double angle = i ? 2 * SagaEngine::Math::kPiD * Unit(stroke.positions) : 0;
        const auto hit = pick(x + static_cast<float>(radius * std::cos(angle)),
                              y + static_cast<float>(radius * std::sin(angle)));
        if (!hit || !hit->point.IsFinite() || !hit->normal.IsFinite() ||
            std::abs(hit->normal.LengthSq() - 1.f) > 1.e-4f ||
            (s.surface && hit->normal.y + 1.e-6f < minimumY)) continue;
        const auto point = hit->point + hit->normal * (s.surface ? s.offset : 0.f);
        if (!point.IsFinite() || std::abs(point.x) > 1.e9f ||
            std::abs(point.y) > 1.e9f || std::abs(point.z) > 1.e9f) continue;
        const ScatterPoint pivot{point.x, Is2D() ? point.y : point.z};
        if (stroke.grid.Near(pivot)) continue;
        const auto ticket = static_cast<unsigned>(Unit(stroke.palette) * stroke.cumulative.back());
        const auto entry = std::upper_bound(stroke.cumulative.begin(), stroke.cumulative.end(), ticket);
        const auto index = static_cast<std::size_t>(entry - stroke.cumulative.begin());
        if (PartCount(index) > stroke.remaining)
        {
            stroke.remaining = 0;
            break;
        }
        auto pose = PlaceWorldPivot(*Source(index).transform, stroke.parent, point,
                                    s.surface && s.alignUp ? &hit->normal : nullptr);
        if (!pose) continue;
        const auto& anchor = Source().transform->position;
        for (std::size_t axis = 0; axis < 3; ++axis) pose->position[axis] -= anchor[axis];
        if (!s.surface) pose->position[Is2D() ? 2 : 1] = 0;
        stroke.grid.Add(pivot);
        stroke.remaining -= PartCount(index);
        stroke.points.push_back(point);
        stroke.choices.push_back(index);
        stroke.copies.push_back(*pose);
    }
}

std::optional<std::string> ObjectBrush::Commit(SceneDocument& scene,
    UndoRedoStack& journal, std::string& error) const
{
    if (stroke_->copies.empty())
    {
        error = Error().empty() ? "No valid hits. Check spacing, the paint plane or the slope limit." : Error();
        return {};
    }
    return CommitCopies(scene, journal, stroke_->copies, " Paint", error, stroke_->choices);
}
}
