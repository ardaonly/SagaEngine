// SPDX-License-Identifier: MPL-2.0

#pragma once

#include "SagaEditor/SceneEditing/SceneDocument.h"

#include <optional>
#include <span>
#include <string>
#include <vector>

namespace SagaEditor
{
class UndoRedoStack;
class ViewportCamera;

struct GizmoVertexSource;
struct GizmoSelectionRoot;
enum class GizmoLayoutAxis : std::uint8_t;
enum class GizmoAlignment : std::uint8_t;
enum class GizmoDistribution : std::uint8_t;

class SceneDocumentTransaction
{
public:
    SceneDocumentTransaction(SceneDocument& document, UndoRedoStack& journal);
    [[nodiscard]] bool RenameEntity(std::string entityId, std::string name);
    /// Match the editor view in one undo step, preserving the camera's parent.
    [[nodiscard]] CameraFrameResult SetCameraFromView(const ViewportCamera& view);
    [[nodiscard]] bool SetPrimaryCamera(std::string entityId);
    [[nodiscard]] bool SetTransform(std::string entityId, SceneTransformReadModel transform);
    [[nodiscard]] bool SetTransforms(std::span<const SceneTransformEdit> edits);
    /// Use SceneSelectionId for root IDs and current world meshes for each subtree.
    /// The caller supplies independent roots from the current scene snapshot.
    [[nodiscard]] bool AlignSelection(std::span<const GizmoSelectionRoot> roots,
                                      GizmoLayoutAxis axis, GizmoAlignment alignment,
                                      std::uint64_t referenceId);
    [[nodiscard]] bool DistributeSelection(std::span<const GizmoSelectionRoot> roots,
                                           GizmoLayoutAxis axis, GizmoDistribution mode);
    /// A whole group descends by the first contact distance. Never moves 2D layers.
    [[nodiscard]] bool DropToGround(std::span<const GizmoSelectionRoot> roots,
                                    std::span<const GizmoVertexSource> ground, float maxDistance);
    /// Each of these is one undoable step. Create and Duplicate return the new id.
    /// `kind` and `place` as in SceneDocument::CreateEntity.
    [[nodiscard]] std::optional<std::string> CreateEntity(
        std::string name, std::optional<std::string> parentEntityId, std::string componentsJson,
        std::string kind = {}, std::string place = {});
    /// Several objects as one step, as SceneDocument::CreateEntityTree.
    [[nodiscard]] std::optional<std::string> CreateEntityTree(
        std::optional<std::string> parentEntityId, std::string treeJson);
    [[nodiscard]] bool DeleteEntities(std::vector<std::string> entityIds);
    [[nodiscard]] std::optional<std::string> DuplicateEntity(std::string entityId);
    /// Copy sibling subtrees together. Result ids follow the selection order.
    [[nodiscard]] std::vector<std::string> DuplicateEntities(const std::vector<std::string>& entityIds);
    [[nodiscard]] bool SetParent(std::string entityId, std::optional<std::string> parentEntityId);
    /// One "Move to ..." step, as SceneDocument::SetPlace.
    [[nodiscard]] bool SetPlace(std::string entityId, std::string place);
    /// One "Change Kind" step, as SceneDocument::SetKind.
    [[nodiscard]] bool SetKind(std::string entityId, std::string kind);
    [[nodiscard]] bool AddComponent(std::string entityId, std::string componentJson);
    /// `attachmentId` picks one behavior of several, as in SceneDocument.
    [[nodiscard]] bool RemoveComponent(std::string entityId, std::string type,
                                       std::string attachmentId = {});
    [[nodiscard]] bool SetComponentProperty(std::string entityId, std::string type,
                                            std::string property, std::string valueJson,
                                            std::string attachmentId = {});
    [[nodiscard]] bool SetTilemapContents(std::string_view entityId, const Tilemap& painted);
    /// One "Change Appearance" step, as SceneDocument::SetAppearance.
    [[nodiscard]] bool SetAppearance(std::string entityId, std::string meshAssetId,
                                     std::string materialAssetId);

private:
    SceneDocument& document_;
    UndoRedoStack& journal_;
};

/// A transform that follows a viewport drag. The scene shows every value
/// along the way, and the whole drag becomes one "Edit Transform" step.
class SceneTransformDrag
{
public:
    SceneTransformDrag(SceneDocument& document, UndoRedoStack& journal, std::string entityId);
    ~SceneTransformDrag();
    SceneTransformDrag(const SceneTransformDrag&) = delete;
    SceneTransformDrag& operator=(const SceneTransformDrag&) = delete;

    [[nodiscard]] bool Update(const SceneTransformReadModel& transform);
    /// Records the drag as one step. False when the drag changed nothing.
    bool Commit();
    /// Puts the transform back as it was before the drag.
    void Cancel();

private:
    void Revert();
    SceneDocument& document_;
    UndoRedoStack& journal_;
    std::string entityId_;
    std::size_t applied_ = 0;
    std::optional<SceneTransformReadModel> last_;
    bool finished_ = false;
};
}
