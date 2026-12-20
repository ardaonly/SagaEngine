// SPDX-License-Identifier: MPL-2.0
#include "SagaEditor/SceneEditing/SceneTransformSelection.h"

#include "SagaEditor/Gizmos/TransformGizmo.h"

#include <array>
#include <cmath>
#include <utility>

namespace SagaEditor
{
using SagaEngine::Math::AffineTransform;
using SagaEngine::Math::Quat;
using SagaEngine::Math::Transform;
using SagaEngine::Math::Vec3;

ViewportRay SelectionFrame::ToLocal(const ViewportRay& world) const noexcept
{
    const auto inverse = axes.Conjugate();
    return {inverse.Rotate(world.origin - pivot), inverse.Rotate(world.direction)};
}

bool SelectionPivot::SetWorldPoint(const SceneDocument& scene,
    const SceneLayoutSelection& layout, Vec3 point)
{
    if (!layout.primary || !point.IsFinite()) return false;
    const auto primary = SceneEntityWorldTransform(scene, layout.primary->entityId);
    const auto inverse = primary.TryInverse();
    if (!inverse) return false;
    if (scene.Dimension() == SceneDimension::TwoD) point.z = primary.position.z;
    const auto anchor = inverse->TransformPoint(point);
    if (!anchor.IsFinite()) return false;
    localPoint = anchor;
    mode = SelectionPivotMode::Custom;
    return true;
}

std::optional<SelectionFrame> TransformFrame(const SceneDocument& scene,
    const SceneLayoutSelection& layout, bool local, const SelectionPivot& pivot)
{
    if (layout.roots.empty()) return {};
    SelectionFrame result;
    double x = 0, y = 0, z = 0;
    for (const auto* root : layout.roots)
    {
        const auto world = SceneEntityWorldTransform(scene, root->entityId);
        if (!world.position.IsFinite()) return {};
        x += world.position.x;
        y += world.position.y;
        z += world.position.z;
        if (local && root == layout.roots.front() && scene.Dimension() != SceneDimension::TwoD)
        {
            if (!(std::abs(world.rotation.NormSq() - 1.f) <= 1.e-4f)) return {};
            result.axes = world.rotation.Normalized();
        }
    }
    const double count = static_cast<double>(layout.roots.size());
    result.pivot = {static_cast<float>(x / count), static_cast<float>(y / count),
                    static_cast<float>(z / count)};
    if (pivot.mode == SelectionPivotMode::Active || pivot.mode == SelectionPivotMode::Custom)
    {
        if (!layout.primary) return {};
        const auto active = SceneEntityWorldTransform(scene, layout.primary->entityId);
        result.pivot = active.position;
        if (pivot.mode == SelectionPivotMode::Custom)
        {
            if (!pivot.localPoint) return {};
            result.pivot = active.TransformPoint(*pivot.localPoint);
            if (scene.Dimension() == SceneDimension::TwoD) result.pivot.z = active.position.z;
        }
    }
    if (!result.pivot.IsFinite()) return {};
    return result;
}

std::optional<SceneTransformSelection> SceneTransformSelection::Capture(
    const SceneDocument& scene, std::span<const SelectableId> ids, bool local,
    const SelectionPivot& pivot)
{
    const auto layout = ResolveSceneLayoutSelection(scene, ids);
    const auto frame = TransformFrame(scene, layout, local, pivot);
    if (!frame) return {};
    SceneTransformSelection drag;
    drag.frame_ = *frame;
    drag.individual_ = pivot.mode == SelectionPivotMode::Individual;
    drag.planar_ = scene.Dimension() == SceneDimension::TwoD;
    drag.ids_.assign(ids.begin(), ids.end());
    drag.sceneId_ = scene.SceneId();
    drag.roots_.reserve(layout.roots.size());
    drag.edits_.reserve(layout.roots.size());
    for (const auto* entity : layout.roots)
    {
        const auto parent = entity->parentEntityId ?
            SceneEntityWorldTransform(scene, *entity->parentEntityId) : AffineTransform{};
        const auto inverse = parent.TryInverse();
        if (!inverse) return {};
        drag.edits_.push_back({entity->entityId, *entity->transform});
        drag.roots_.push_back({*entity->transform,
            SceneEntityWorldTransform(scene, entity->entityId), *inverse});
    }
    drag.affected_.reserve(layout.rootByEntity.size());
    for (const auto& [id, owner] : layout.rootByEntity)
        drag.affected_.emplace(std::string(id), owner);
    return drag;
}

const std::vector<SceneTransformEdit>& SceneTransformSelection::Edits() const noexcept
{
    static const std::vector<SceneTransformEdit> empty;
    return previewValid_ ? edits_ : empty;
}

void SceneTransformSelection::ResetPreview() noexcept
{
    previewValid_ = false;
    offset_ = {};
    linear_ = {};
}

namespace
{
Vec3 ToVector(const std::array<double, 3>& v) noexcept
{
    return {static_cast<float>(v[0]), static_cast<float>(v[1]), static_cast<float>(v[2])};
}
}

std::optional<SceneTransformReadModel> SceneTransformSelection::DragDelta(
    TransformGizmo& gizmo, const ViewportRay& cursor, const ViewportCamera& camera,
    float width, float height, TransformGizmoSnap snap, MoveSnapMode mode,
    const std::function<std::optional<SelectionMeshHit>(const ViewportRay&)>& pick,
    bool* snappedToMesh) const
{
    if (snappedToMesh) *snappedToMesh = false;
    const auto ray = frame_.ToLocal(cursor);
    const auto ordinary = [&] { return gizmo.UpdateDrag(ray, snap, {}); };
    if (!snap.enabled || !gizmo.IsDragging() || gizmo.GetMode() != GizmoMode::Translate)
        return ordinary();

    const auto inverse = frame_.axes.Conjugate();
    const bool surface = mode == MoveSnapMode::Surface || mode == MoveSnapMode::AlignSurface;
    if (mode == MoveSnapMode::Increment || mode == MoveSnapMode::Grid || (surface && planar_))
    {
        snap.translationMode = mode == MoveSnapMode::Grid ? GizmoTranslationSnap::WorldGrid
                                                         : GizmoTranslationSnap::DragIncrement;
        snap.gridOrigin = inverse.Rotate(-frame_.pivot);
        return ordinary();
    }

    // Missing geometry must release the held feature without jumping to a grid.
    snap.translateStep = 0.f;
    snap.translationTarget.reset();
    if (!pick || !(width > 0 && height > 0) || !std::isfinite(width) || !std::isfinite(height))
        return ordinary();
    if (surface)
    {
        // Free placement follows the pointer and intentionally releases the axis.
        const auto target = pick(cursor);
        if (!target) return ordinary();
        const auto face = target->source.SurfaceAt(cursor, target->hit);
        if (!face) return ordinary();
        const auto offset = inverse.Rotate(face->point - frame_.pivot);
        if (!offset.IsFinite()) return {};
        SceneTransformReadModel delta;
        delta.position = {offset.x, offset.y, offset.z};
        if (mode == MoveSnapMode::AlignSurface)
        {
            if (roots_.empty()) return {};
            const auto up = roots_.front().world.yAxis.TryNormalize();
            if (!up) return {};
            const auto turn = Quat::FromToRotation(inverse.Rotate(*up), inverse.Rotate(face->normal));
            delta.rotation = {turn.x, turn.y, turn.z, turn.w};
        }
        if (snappedToMesh) *snappedToMesh = true;
        return delta;
    }

    if (!(snap.featureRadiusPixels > 0.f) || !std::isfinite(snap.featureRadiusPixels))
        return ordinary();
    // A handle can be far from its pivot. Probe the moving pivot, without
    // updating the gizmo's sticky candidate until the real query is ready.
    const auto raw = std::as_const(gizmo).UpdateDrag(ray, {});
    if (!raw) return ordinary();
    const auto pivot = frame_.pivot + frame_.axes.Rotate(ToVector(raw->position));
    const auto pixel = WorldToScreen(camera, pivot, width, height);
    if (!pixel || !((*pixel)[0] >= 0 && (*pixel)[0] < width &&
                    (*pixel)[1] >= 0 && (*pixel)[1] < height)) return ordinary();
    const auto target = pick(ScreenToWorldRay(camera, (*pixel)[0], (*pixel)[1], width, height));
    if (!target) return ordinary();

    // Convert just the instance transform. The shared mesh stays in object space.
    auto source = target->source;
    source.world.position -= frame_.pivot;
    const AffineTransform basis = Transform::FromPositionRotation({}, inverse);
    source.world = basis.CombineWith(source.world);
    const float radius = snap.featureRadiusPixels *
                         TransformGizmo::WorldUnitsPerPixel(camera, pivot, height);
    const auto delta = mode == MoveSnapMode::Vertex
        ? gizmo.UpdateVertexDrag(ray, snap, source, target->hit, radius)
        : gizmo.UpdateEdgeDrag(ray, snap, source, target->hit, radius,
            mode == MoveSnapMode::Midpoint ? GizmoEdgeMode::Midpoint : GizmoEdgeMode::Nearest);
    if (snappedToMesh) *snappedToMesh = delta && gizmo.ActiveSnapId();
    return delta;
}

void SceneTransformSelection::PreviewPivot(const SceneTransformReadModel& delta) noexcept
{
    ResetPreview();
    const auto offset = frame_.axes.Rotate(ToVector(delta.position));
    if (offset.IsFinite() && (!planar_ || offset.z == 0.f)) offset_ = offset;
}

bool SceneTransformSelection::Preview(const SceneTransformReadModel& delta)
{
    ResetPreview();
    const auto& q = delta.rotation;
    const Quat turn{static_cast<float>(q[0]), static_cast<float>(q[1]),
                    static_cast<float>(q[2]), static_cast<float>(q[3])};
    const Vec3 shift = frame_.axes.Rotate(ToVector(delta.position));
    auto scale = ToVector(delta.scale);
    if (!shift.IsFinite() || !scale.IsFinite() || !(std::abs(turn.NormSq() - 1.f) <= 1.e-4f))
        return false;
    if (planar_)
    {
        if (shift.z != 0 || turn.x != 0 || turn.y != 0) return false;
        scale.z = 1;
    }
    const bool rotates = turn.x != 0 || turn.y != 0 || turn.z != 0;
    const bool scales = scale != Vec3::One();
    if (!rotates && !scales && shift == Vec3::Zero()) return true;

    // Express the delta in world axes. Keep the pivot separate to avoid
    // cancelling large world coordinates when computing small translations.
    AffineTransform linear;
    if (rotates || scales)
    {
        const AffineTransform basis = Transform::FromPositionRotation({}, frame_.axes);
        const AffineTransform inverse = Transform::FromPositionRotation({}, frame_.axes.Conjugate());
        linear = basis.CombineWith(Transform{{}, turn.Normalized(), scale}).CombineWith(inverse);
    }
    for (std::size_t i = 0; i < roots_.size(); ++i)
    {
        const auto& root = roots_[i];
        auto next = root.local;
        const Vec3 arm = individual_ ? Vec3::Zero() : root.world.position - frame_.pivot;
        const Vec3 motion = shift + (linear.TransformVector(arm) - arm);
        const Vec3 localMotion = root.inverseParent.TransformVector(motion);
        if (!localMotion.IsFinite()) return false;
        next.position[0] += localMotion.x;
        next.position[1] += localMotion.y;
        next.position[2] += localMotion.z;
        if (rotates || scales)
        {
            // A non-uniformly scaled parent can turn a rotation into shear.
            // Reject the entire preview if the document cannot store it exactly.
            const auto local = root.inverseParent.CombineWith(linear.CombineWith(root.world))
                                   .TryToTransform();
            if (!local) return false;
            const auto& r = local->rotation;
            if (rotates) next.rotation = {r.x, r.y, r.z, r.w};
            for (int axis = 0; axis < 3; ++axis)
            {
                const double v = local->scale[axis];
                if (std::abs(v - next.scale[axis]) > 1.e-6 * std::abs(next.scale[axis]))
                    next.scale[axis] = v;
            }
        }
        edits_[i].transform = next;
    }
    previewValid_ = true;
    offset_ = shift;
    linear_ = linear;
    return true;
}

AffineTransform SceneTransformSelection::PreviewWorld(const EditorRenderEntitySnapshot& entity) const noexcept
{
    const auto& original = entity.worldTransform;
    if (!previewValid_) return original;
    Vec3 pivot = frame_.pivot;
    if (individual_)
    {
        const auto owner = affected_.find(entity.sceneEntityId);
        if (owner == affected_.end()) return original;
        pivot = roots_[owner->second].world.position;
    }
    const auto relative = original.position - pivot;
    auto world = linear_.CombineWith(original);
    world.position = original.position + (linear_.TransformVector(relative) - relative) + offset_;
    return world;
}

void SceneTransformSelection::ApplyPreview(EditorRenderSceneSnapshot& snapshot) const
{
    if (!previewValid_) return;
    for (auto& entity : snapshot.entities)
        if (Affects(entity.sceneEntityId)) entity.worldTransform = PreviewWorld(entity);
}
} // namespace SagaEditor
