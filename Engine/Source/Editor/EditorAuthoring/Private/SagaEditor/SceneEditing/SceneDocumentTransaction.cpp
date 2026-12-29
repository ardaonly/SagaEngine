// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/SceneEditing/SceneDocumentTransaction.h"
#include "SagaEditor/SceneEditing/SceneObjectKinds.h"
#include "SagaEditor/SceneEditing/SceneObjectPresets.h"

#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/Gizmos/GizmoPlacement.h"
#include "SagaEditor/SceneEditing/SceneSelectionIdentity.h"
#include "SagaEditor/Viewport/EditorRenderSceneSnapshot.h"
#include "SagaEditor/Viewport/ViewportCamera.h"
#include "SagaEngine/Math/MathConstants.h"
#include "SagaEngine/Math/Quat.h"

#include <cmath>
#include <unordered_map>

namespace SagaEditor
{
namespace
{
class SceneMutationAction final : public IEditorAction
{
public:
    SceneMutationAction(std::string label, std::function<bool()> execute,
                        SceneDocument& document)
        : label_(std::move(label)), execute_(std::move(execute)), document_(document) {}
    void Execute() override
    {
        if (executedOnce_) (void)document_.Redo();
        else
        {
            // Release captures, including borrowed inputs, before storing the action.
            auto first = std::move(execute_);
            succeeded_ = first();
            executedOnce_ = true;
        }
    }
    void Undo() override { if (succeeded_) (void)document_.Undo(); }
    [[nodiscard]] bool Succeeded() const noexcept { return succeeded_; }
    std::string GetLabel() const override { return label_; }
private:
    std::string label_;
    std::function<bool()> execute_;
    SceneDocument& document_;
    bool executedOnce_ = false;
    bool succeeded_ = false;
};
}

SceneDocumentTransaction::SceneDocumentTransaction(SceneDocument& document,
                                                   UndoRedoStack& journal)
    : document_(document), journal_(journal) {}

bool SceneDocumentTransaction::RenameEntity(std::string entityId, std::string name)
{
    if (name.empty() || !document_.FindEntity(entityId)) return false;
    journal_.Push(std::make_unique<SceneMutationAction>("Rename Entity",
        [this, entityId = std::move(entityId), name = std::move(name)]
        { return document_.RenameEntity(entityId, name); }, document_));
    return true;
}

bool SceneDocumentTransaction::SetTransform(std::string entityId,
                                            SceneTransformReadModel transform)
{
    const auto* entity = document_.FindEntity(entityId);
    if (!entity || !entity->transform) return false;
    for (const auto value : transform.position) if (!std::isfinite(value)) return false;
    for (const auto value : transform.rotation) if (!std::isfinite(value)) return false;
    for (const auto value : transform.scale) if (!std::isfinite(value)) return false;
    journal_.Push(std::make_unique<SceneMutationAction>("Edit Transform",
        [this, entityId = std::move(entityId), transform]
        { return document_.SetTransform(entityId, transform); }, document_));
    return true;
}

namespace
{
/// Pushes the mutation and reports whether it took effect. A refused change
/// leaves no step behind to undo.
bool PushMutation(UndoRedoStack& journal, SceneDocument& document, std::string label,
                  std::function<bool()> execute)
{
    auto action = std::make_unique<SceneMutationAction>(std::move(label), std::move(execute), document);
    auto* observed = action.get();
    action->Execute();
    if (!observed->Succeeded()) return false;
    journal.PushExecuted(std::move(action));
    return true;
}

bool CommitLayout(UndoRedoStack& journal, SceneDocument& document, const char* label,
                  std::span<const GizmoSelectionRoot> roots, const GizmoSelectionEdits& edits)
{
    if (edits.size() != roots.size()) return false;
    std::unordered_map<std::uint64_t, std::size_t> selected;
    selected.reserve(roots.size());
    for (std::size_t i = 0; i < roots.size(); ++i)
    {
        if (roots[i].id == kInvalidSelectableId || edits[i].id != roots[i].id ||
            !selected.emplace(roots[i].id, i).second) return false;
    }

    // Resolve stable selection IDs once. Never interpret a mesh instance as an entity.
    std::unordered_map<std::string_view, const SceneEntityReadModel*> byEntityId;
    byEntityId.reserve(document.Entities().size());
    std::vector<const SceneEntityReadModel*> targets(roots.size(), nullptr);
    for (const auto& entity : document.Entities())
    {
        byEntityId.emplace(entity.entityId, &entity);
        const auto found = selected.find(SceneSelectionId(document.SceneId(), entity.entityId));
        if (found == selected.end()) continue;
        auto& target = targets[found->second];
        if (target) return false;
        target = &entity;
    }

    std::vector<ScenePositionEdit> positions;
    positions.reserve(roots.size());
    for (std::size_t i = 0; i < roots.size(); ++i)
    {
        const auto* entity = targets[i];
        if (!entity || !entity->transform) return false;
        const auto& current = *entity->transform;
        const auto& start = roots[i].local;
        if (current.position != start.position || current.rotation != start.rotation ||
            current.scale != start.scale) return false;

        // A child already moves with a selected ancestor, even across unselected levels.
        auto* ancestor = entity;
        std::size_t remaining = byEntityId.size();
        while (ancestor->parentEntityId)
        {
            if (remaining-- == 0) return false;
            const auto parent = byEntityId.find(*ancestor->parentEntityId);
            if (parent == byEntityId.end()) return false;
            ancestor = parent->second;
            if (selected.contains(SceneSelectionId(document.SceneId(), ancestor->entityId)))
                return false;
        }
        if (current.position != edits[i].local.position)
            positions.push_back({entity->entityId, edits[i].local.position});
    }
    if (positions.empty()) return false;
    return PushMutation(journal, document, label,
        [&document, editsToApply = std::move(positions)]() mutable
        {
            // Only the first execution needs the edits. Redo uses the document history.
            const auto batch = std::move(editsToApply);
            return document.SetPositions(batch);
        });
}
}

bool SceneDocumentTransaction::SetTransforms(std::span<const SceneTransformEdit> edits)
{
    // PushMutation runs the callback synchronously. Redo uses the document history.
    return PushMutation(journal_, document_, edits.size() == 1 ? "Edit Transform" : "Transform Selection",
        [&document = document_, edits] { return document.SetTransforms(edits); });
}

bool SceneDocumentTransaction::AlignSelection(std::span<const GizmoSelectionRoot> roots,
                                               GizmoLayoutAxis axis, GizmoAlignment alignment,
                                               std::uint64_t referenceId)
{
    if (roots.size() < 2 || (document_.Dimension() == SceneDimension::TwoD &&
                             axis == GizmoLayoutAxis::Z)) return false;
    const auto edits = SagaEditor::AlignSelection(roots, axis, alignment, referenceId);
    return edits && CommitLayout(journal_, document_, "Align Selection", roots, *edits);
}

bool SceneDocumentTransaction::DistributeSelection(std::span<const GizmoSelectionRoot> roots,
                                                    GizmoLayoutAxis axis, GizmoDistribution mode)
{
    if (roots.size() < 3 || (document_.Dimension() == SceneDimension::TwoD &&
                             axis == GizmoLayoutAxis::Z)) return false;
    const auto edits = SagaEditor::DistributeSelection(roots, axis, mode);
    return edits && CommitLayout(journal_, document_, "Distribute Selection", roots, *edits);
}

bool SceneDocumentTransaction::DropToGround(std::span<const GizmoSelectionRoot> roots,
                                              std::span<const GizmoVertexSource> ground,
                                              float maxDistance)
{
    if (document_.Dimension() != SceneDimension::ThreeD) return false;
    const auto placement = SagaEditor::DropSelectionToGround(roots, ground, maxDistance);
    return placement && placement->distance > 0.0 &&
           CommitLayout(journal_, document_, "Drop to Ground", roots, placement->edits);
}

std::optional<std::string> SceneDocumentTransaction::CreateEntity(
    std::string name, std::optional<std::string> parentEntityId, std::string componentsJson,
    std::string kind, std::string place)
{
    std::optional<std::string> created;
    if (!PushMutation(journal_, document_, "Create Entity", [&]
        {
            created = document_.CreateEntity(name, parentEntityId, componentsJson, kind, place);
            return created.has_value();
        })) return std::nullopt;
    return created;
}

std::optional<std::string> SceneDocumentTransaction::CreateEntityTree(
    std::optional<std::string> parentEntityId, std::string treeJson)
{
    std::optional<std::string> created;
    if (!PushMutation(journal_, document_, "Create Entity", [&]
        {
            created = document_.CreateEntityTree(parentEntityId, treeJson);
            return created.has_value();
        })) return std::nullopt;
    return created;
}

bool SceneDocumentTransaction::DeleteEntities(std::vector<std::string> entityIds)
{
    return PushMutation(journal_, document_,
        entityIds.size() == 1 ? "Delete Entity" : "Delete Entities",
        [this, entityIds] { return document_.DeleteEntities(entityIds); });
}

std::optional<std::string> SceneDocumentTransaction::DuplicateEntity(std::string entityId)
{
    std::optional<std::string> copy;
    if (!PushMutation(journal_, document_, "Duplicate Entity", [&]
        {
            copy = document_.DuplicateEntity(entityId);
            return copy.has_value();
        })) return std::nullopt;
    return copy;
}

std::vector<std::string> SceneDocumentTransaction::DuplicateEntities(const std::vector<std::string>& entityIds)
{
    std::vector<std::string> copies;
    if (!PushMutation(journal_, document_, "Duplicate Objects", [&]
        {
            copies = document_.DuplicateEntities(entityIds);
            return !copies.empty();
        })) return {};
    return copies;
}

bool SceneDocumentTransaction::SetParent(std::string entityId,
                                         std::optional<std::string> parentEntityId)
{
    return PushMutation(journal_, document_, "Change Parent",
        [this, entityId, parentEntityId] { return document_.SetParent(entityId, parentEntityId); });
}

bool SceneDocumentTransaction::SetPlace(std::string entityId, std::string place)
{
    const std::string label = "Move to " + std::string(ScenePlaceLabel(place));
    return PushMutation(journal_, document_, label,
        [this, entityId, place] { return document_.SetPlace(entityId, place); });
}

bool SceneDocumentTransaction::SetKind(std::string entityId, std::string kind)
{
    return PushMutation(journal_, document_, "Change Kind",
        [this, entityId, kind] { return document_.SetKind(entityId, kind); });
}

bool SceneDocumentTransaction::SetPrimaryCamera(std::string entityId)
{
    return PushMutation(journal_, document_, "Choose Game Camera",
        [this, entityId = std::move(entityId)] { return document_.SetPrimaryCamera(entityId); });
}

CameraFrameResult SceneDocumentTransaction::SetCameraFromView(const ViewportCamera& view)
{
    using Result = CameraFrameResult;
    using SagaEngine::Math::Quat;
    const auto target = document_.CameraTarget();
    if (target.kind == SceneCameraTarget::Kind::NeedsPrimary) return Result::NeedsPrimary;
    const bool ortho = view.mode == ProjectionMode::Orthographic;
    if ((!ortho && view.mode != ProjectionMode::Perspective) ||
        (document_.Dimension() == SceneDimension::TwoD && !ortho) ||
        !std::isfinite(view.yawRadians) || !std::isfinite(view.pitchRadians) ||
        !std::isfinite(view.orbitRadius) || view.orbitRadius <= 0 ||
        (ortho && (!std::isfinite(view.orthoHalfHeight) || view.orthoHalfHeight <= 0)) ||
        (!ortho && !(view.fovYRadians > 0 && view.fovYRadians < SagaEngine::Math::kPiD)))
        return Result::InvalidView;

    auto position = view.GetPosition();
    if (!position.IsFinite()) return Result::InvalidView;
    auto rotation = Quat::FromEuler(static_cast<float>(view.pitchRadians),
                                    static_cast<float>(view.yawRadians), 0.0f);
    const bool create = target.kind == SceneCameraTarget::Kind::Empty;
    if (!create)
    {
        const auto* entity = document_.FindEntity(target.entityId);
        if (!entity || !entity->transform) return Result::Rejected;
        if (entity->parentEntityId)
        {
            // A scaled hierarchy can shear the position basis. Camera orientation
            // follows the authored quaternion chain, just like the renderer.
            const auto parent = SceneEntityWorldTransform(document_, *entity->parentEntityId);
            const auto inverse = parent.TryInverse();
            if (!inverse) return Result::InvalidParent;
            position = inverse->TransformPoint(position);
            rotation = inverse->rotation * rotation;
            if (!position.IsFinite()) return Result::InvalidParent;
        }
    }
    if (!std::isfinite(rotation.NormSq())) return Result::InvalidView;
    rotation = rotation.Normalized();
    SceneCameraFrame frame;
    frame.position = {position.x, position.y, position.z};
    frame.rotation = {rotation.x, rotation.y, rotation.z, rotation.w};
    frame.nearClip = view.nearPlane;
    frame.farClip = view.farPlane;
    if (ortho) frame.orthographicSize = view.orthoHalfHeight;
    else frame.verticalFovDegrees = view.fovYRadians * (180.0 / SagaEngine::Math::kPiD);

    Result result = Result::Rejected;
    const auto label = create ? "Create Camera from View" : "Set Camera from View";
    (void)PushMutation(journal_, document_, label, [&]
    {
        result = document_.SetCameraFrame(target.entityId, frame);
        return result == Result::Created || result == Result::Updated;
    });
    return result;
}

bool SceneDocumentTransaction::AddComponent(std::string entityId, std::string componentJson)
{
    return PushMutation(journal_, document_, "Add Component", [this, entityId, componentJson]
        { return document_.AddComponent(entityId, componentJson); });
}

bool SceneDocumentTransaction::RemoveComponent(std::string entityId, std::string type,
                                               std::string attachmentId)
{
    return PushMutation(journal_, document_, "Remove Component", [this, entityId, type, attachmentId]
        { return document_.RemoveComponent(entityId, type, attachmentId); });
}

bool SceneDocumentTransaction::SetTilemapContents(std::string_view entityId, const Tilemap& painted)
{
    return PushMutation(journal_, document_, "Paint Terrain",
        [this, entityId, &painted] { return document_.SetTilemapContents(entityId, painted); });
}

bool SceneDocumentTransaction::SetComponentProperty(std::string entityId, std::string type,
                                                    std::string property, std::string valueJson,
                                                    std::string attachmentId)
{
    return PushMutation(journal_, document_, "Edit " + ComponentDisplayName(type),
        [this, entityId, type, property, valueJson, attachmentId]
        { return document_.SetComponentProperty(entityId, type, property, valueJson, attachmentId); });
}

bool SceneDocumentTransaction::SetAppearance(std::string entityId, std::string meshAssetId,
                                             std::string materialAssetId)
{
    return PushMutation(journal_, document_, "Change Appearance",
        [this, entityId, meshAssetId, materialAssetId]
        { return document_.SetAppearance(entityId, meshAssetId, materialAssetId); });
}

SceneTransformDrag::SceneTransformDrag(SceneDocument& document, UndoRedoStack& journal,
                                       std::string entityId)
    : document_(document), journal_(journal), entityId_(std::move(entityId)) {}

SceneTransformDrag::~SceneTransformDrag() { if (!finished_) Cancel(); }

bool SceneTransformDrag::Update(const SceneTransformReadModel& transform)
{
    if (finished_) return false;
    for (const auto value : transform.position) if (!std::isfinite(value)) return false;
    for (const auto value : transform.rotation) if (!std::isfinite(value)) return false;
    for (const auto value : transform.scale) if (!std::isfinite(value)) return false;
    if (!document_.SetTransform(entityId_, transform)) return false;
    ++applied_;
    last_ = transform;
    return true;
}

void SceneTransformDrag::Revert()
{
    for (; applied_ > 0; --applied_) (void)document_.Undo();
}

bool SceneTransformDrag::Commit()
{
    if (finished_) return false;
    finished_ = true;
    if (applied_ == 0 || !last_) return false;
    Revert();
    return SceneDocumentTransaction(document_, journal_).SetTransform(entityId_, *last_);
}

void SceneTransformDrag::Cancel()
{
    finished_ = true;
    Revert();
}

} // namespace SagaEditor
