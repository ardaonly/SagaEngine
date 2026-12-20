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
    [[nodiscard]] const std::vector<SceneTransformEdit>& Edits() const noexcept { return edits_; }
    [[nodiscard]] SagaEngine::Math::Vec3 Pivot() const noexcept { return frame_.pivot + offset_; }
    [[nodiscard]] bool Preview(const SceneTransformReadModel& delta);
    void ResetPreview() noexcept;
    void ApplyPreview(EditorRenderSceneSnapshot& snapshot) const;
private:
    struct Root
    {
        std::string id;
        SceneTransformReadModel local;
        SagaEngine::Math::AffineTransform world, inverseParent;
    };
    SelectionFrame frame_{};
    std::vector<SelectableId> ids_;
    std::vector<Root> roots_;
    std::unordered_set<std::string> affected_;
    std::vector<SceneTransformEdit> edits_;
    SagaEngine::Math::AffineTransform linear_{};
    SagaEngine::Math::Vec3 offset_{};
    bool planar_ = false;
};
} // namespace SagaEditor
