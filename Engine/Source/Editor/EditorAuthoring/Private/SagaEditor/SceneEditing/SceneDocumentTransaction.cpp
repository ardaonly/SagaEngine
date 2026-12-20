// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/SceneEditing/SceneDocumentTransaction.h"
#include "SagaEditor/SceneEditing/SceneObjectPresets.h"

#include "SagaEditor/Commands/UndoRedoStack.h"

#include <cmath>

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
        else { succeeded_ = execute_(); executedOnce_ = true; }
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
}

std::optional<std::string> SceneDocumentTransaction::CreateEntity(
    std::string name, std::optional<std::string> parentEntityId, std::string componentsJson)
{
    std::optional<std::string> created;
    if (!PushMutation(journal_, document_, "Create Entity", [&]
        {
            created = document_.CreateEntity(name, parentEntityId, componentsJson);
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

bool SceneDocumentTransaction::SetParent(std::string entityId,
                                         std::optional<std::string> parentEntityId)
{
    return PushMutation(journal_, document_, "Change Parent",
        [this, entityId, parentEntityId] { return document_.SetParent(entityId, parentEntityId); });
}

bool SceneDocumentTransaction::SetDimension(SceneDimension dimension)
{
    return PushMutation(journal_, document_,
        dimension == SceneDimension::TwoD ? "Make Scene 2D" : "Make Scene 3D",
        [this, dimension] { return document_.SetDimension(dimension); });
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

bool SceneDocumentTransaction::SetComponentProperty(std::string entityId, std::string type,
                                                    std::string property, std::string valueJson,
                                                    std::string attachmentId)
{
    return PushMutation(journal_, document_, "Edit " + ComponentDisplayName(type),
        [this, entityId, type, property, valueJson, attachmentId]
        { return document_.SetComponentProperty(entityId, type, property, valueJson, attachmentId); });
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
