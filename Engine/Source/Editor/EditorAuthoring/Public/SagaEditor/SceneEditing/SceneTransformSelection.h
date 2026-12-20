// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEditor/SceneEditing/SceneLayoutSelection.h"
#include "SagaEditor/Viewport/EditorRenderSceneSnapshot.h"
#include "SagaEditor/Viewport/ViewportRay.h"

#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

namespace SagaEditor
{
/// One rigid coordinate frame for drawing, picking and snapping the selection.
struct SelectionFrame
{
    SagaEngine::Math::Vec3 pivot{};
    SagaEngine::Math::Quat axes = SagaEngine::Math::Quat::Identity();

    [[nodiscard]] ViewportRay ToLocal(const ViewportRay& world) const noexcept;
};

[[nodiscard]] std::optional<SelectionFrame> TransformFrame(
    const SceneDocument& scene, const SceneLayoutSelection& layout, bool local);

/// Captures values only. No read-model pointers survive a scene change.
/// All updates are absolute from the press and leave both undo stacks untouched.
class SceneTransformSelection
{
public:
    [[nodiscard]] static std::optional<SceneTransformSelection> Capture(
        const SceneDocument& scene, std::span<const SelectableId> ids, bool local);
    [[nodiscard]] const SelectionFrame& Frame() const noexcept { return frame_; }
    [[nodiscard]] const std::vector<SelectableId>& Selection() const noexcept { return ids_; }
    [[nodiscard]] const std::vector<SceneTransformEdit>& Edits() const noexcept;
    [[nodiscard]] const std::string& SceneId() const noexcept { return sceneId_; }
    [[nodiscard]] bool Affects(const std::string& id) const { return affected_.contains(id); }
    [[nodiscard]] SagaEngine::Math::AffineTransform PreviewWorld(
        const SagaEngine::Math::AffineTransform& original) const noexcept;
    [[nodiscard]] SagaEngine::Math::Vec3 Pivot() const noexcept { return frame_.pivot + offset_; }
    [[nodiscard]] bool Preview(const SceneTransformReadModel& delta);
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
    std::unordered_set<std::string> affected_;
    std::string sceneId_;
    // One slot per root. Invalid or reset deltas hide the entire buffer.
    std::vector<SceneTransformEdit> edits_;
    bool previewValid_ = false;
    SagaEngine::Math::AffineTransform linear_{};
    SagaEngine::Math::Vec3 offset_{};
    bool planar_ = false;
};
} // namespace SagaEditor
