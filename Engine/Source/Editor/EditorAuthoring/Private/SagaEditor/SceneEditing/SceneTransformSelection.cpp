// SPDX-License-Identifier: MPL-2.0
#include "SagaEditor/SceneEditing/SceneTransformSelection.h"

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

std::optional<SelectionFrame> TransformFrame(const SceneDocument& scene,
    const SceneLayoutSelection& layout, bool local)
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
    return result;
}

std::optional<SceneTransformSelection> SceneTransformSelection::Capture(
    const SceneDocument& scene, std::span<const SelectableId> ids, bool local)
{
    const auto layout = ResolveSceneLayoutSelection(scene, ids);
    const auto frame = TransformFrame(scene, layout, local);
    if (!frame) return {};
    SceneTransformSelection drag;
    drag.frame_ = *frame;
    drag.planar_ = scene.Dimension() == SceneDimension::TwoD;
    drag.ids_.assign(ids.begin(), ids.end());
    drag.roots_.reserve(layout.roots.size());
    for (const auto* entity : layout.roots)
    {
        const auto parent = entity->parentEntityId ?
            SceneEntityWorldTransform(scene, *entity->parentEntityId) : AffineTransform{};
        const auto inverse = parent.TryInverse();
        if (!inverse) return {};
        drag.roots_.push_back({entity->entityId, *entity->transform,
            SceneEntityWorldTransform(scene, entity->entityId), *inverse});
    }
    for (const auto& entry : layout.rootByEntity) drag.affected_.emplace(entry.first);
    return drag;
}

void SceneTransformSelection::ResetPreview() noexcept
{
    edits_.clear();
    offset_ = {};
    linear_ = {};
}

bool SceneTransformSelection::Preview(const SceneTransformReadModel& delta)
{
    ResetPreview();
    const auto vec = [](const auto& v)
    {
        return Vec3{static_cast<float>(v[0]), static_cast<float>(v[1]), static_cast<float>(v[2])};
    };
    const auto& q = delta.rotation;
    const Quat turn{static_cast<float>(q[0]), static_cast<float>(q[1]),
                    static_cast<float>(q[2]), static_cast<float>(q[3])};
    const Vec3 shift = frame_.axes.Rotate(vec(delta.position));
    auto scale = vec(delta.scale);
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
    std::vector<SceneTransformEdit> pending;
    pending.reserve(roots_.size());
    for (const auto& root : roots_)
    {
        auto next = root.local;
        const Vec3 arm = root.world.position - frame_.pivot;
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
        pending.push_back({root.id, next});
    }
    edits_ = std::move(pending);
    offset_ = shift;
    linear_ = linear;
    return true;
}

void SceneTransformSelection::ApplyPreview(EditorRenderSceneSnapshot& snapshot) const
{
    if (edits_.empty()) return;
    for (auto& entity : snapshot.entities)
    {
        if (!affected_.contains(entity.sceneEntityId)) continue;
        auto& world = entity.worldTransform;
        const auto relative = world.position - frame_.pivot;
        const auto position = world.position + (linear_.TransformVector(relative) - relative) + offset_;
        world = linear_.CombineWith(world);
        world.position = position;
    }
}
} // namespace SagaEditor
