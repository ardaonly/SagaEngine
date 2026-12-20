// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEditor/Gizmos/GizmoSnapping.h"
#include "SagaEditor/SceneEditing/SceneLayoutSelection.h"
#include "SagaEditor/Viewport/EditorRenderSceneSnapshot.h"
#include "SagaEditor/Viewport/ViewportRay.h"

#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace SagaEditor
{
class TransformGizmo;
enum class MoveSnapMode { Increment, Grid, Vertex, Edge, Midpoint, Surface, AlignSurface };

/// Borrowed geometry. Consume the hit synchronously before the next scene load.
struct SelectionMeshHit
{
    GizmoVertexSource source;
    MeshSurfaceHit hit;
};

enum class SelectionPivotMode { Center, Active, Individual, Custom };

/// Viewport state. The custom point follows the primary entity through edits and undo.
struct SelectionPivot
{
    SelectionPivotMode mode = SelectionPivotMode::Center;
    std::optional<SagaEngine::Math::Vec3> localPoint;

    [[nodiscard]] bool SetWorldPoint(const SceneDocument& scene,
        const SceneLayoutSelection& layout, SagaEngine::Math::Vec3 point);
};

/// One rigid coordinate frame for drawing, picking and snapping the selection.
struct SelectionFrame
{
    SagaEngine::Math::Vec3 pivot{};
    SagaEngine::Math::Quat axes = SagaEngine::Math::Quat::Identity();

    [[nodiscard]] ViewportRay ToLocal(const ViewportRay& world) const noexcept;
};

[[nodiscard]] std::optional<SelectionFrame> TransformFrame(
    const SceneDocument& scene, const SceneLayoutSelection& layout, bool local,
    const SelectionPivot& pivot = {});

/// Captures values only. No read-model pointers survive a scene change.
/// All updates are absolute from the press and leave both undo stacks untouched.
class SceneTransformSelection
{
public:
    [[nodiscard]] static std::optional<SceneTransformSelection> Capture(
        const SceneDocument& scene, std::span<const SelectableId> ids, bool local,
        const SelectionPivot& pivot = {});
    [[nodiscard]] const SelectionFrame& Frame() const noexcept { return frame_; }
    [[nodiscard]] const std::vector<SelectableId>& Selection() const noexcept { return ids_; }
    [[nodiscard]] const std::vector<SceneTransformEdit>& Edits() const noexcept;
    [[nodiscard]] const std::string& SceneId() const noexcept { return sceneId_; }
    [[nodiscard]] bool Affects(const std::string& id) const { return affected_.contains(id); }
    [[nodiscard]] SagaEngine::Math::AffineTransform PreviewWorld(
        const EditorRenderEntitySnapshot& entity) const noexcept;
    [[nodiscard]] SagaEngine::Math::Vec3 Pivot() const noexcept { return frame_.pivot + offset_; }
    /// The cursor ray is in world space. Return a delta in the original handle
    /// frame, suitable for both Preview and PreviewPivot. Sizes are physical pixels.
    [[nodiscard]] std::optional<SceneTransformReadModel> DragDelta(
        TransformGizmo& gizmo, const ViewportRay& cursor, const ViewportCamera& camera,
        float width, float height, TransformGizmoSnap snap, MoveSnapMode mode,
        const std::function<std::optional<SelectionMeshHit>(const ViewportRay&)>& pick,
        bool* snappedToMesh = nullptr) const;
    [[nodiscard]] bool Preview(const SceneTransformReadModel& delta);
    /// Move only the temporary handle, with no entity edits to publish.
    void PreviewPivot(const SceneTransformReadModel& delta) noexcept;
    void ResetPreview() noexcept;
    void ApplyPreview(EditorRenderSceneSnapshot& snapshot) const;
private:
    struct Root
    {
        SceneTransformReadModel local;
        SagaEngine::Math::AffineTransform world, inverseParent;
    };
    SelectionFrame frame_{};
    std::vector<SelectableId> ids_;
    std::vector<Root> roots_;
    // Maps descendants to the independent root whose origin they rotate around.
    std::unordered_map<std::string, std::size_t> affected_;
    bool individual_ = false;
    std::string sceneId_;
    // One slot per root. Invalid or reset deltas hide the entire buffer.
    std::vector<SceneTransformEdit> edits_;
    bool previewValid_ = false;
    SagaEngine::Math::AffineTransform linear_{};
    SagaEngine::Math::Vec3 offset_{};
    bool planar_ = false;
};
} // namespace SagaEditor
