// SPDX-License-Identifier: MPL-2.0
/// @file SceneBatchCheck.cpp
/// @brief Exercise the editor document and undo journal without touching input scenes.

#include "SagaEditorLab/Scenario/SceneBatchCheck.h"
#include "SagaEditorLab/Scenario/EditorHostScenarioRuntimeAdapter.h"

#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/Documents/Document.h"
#include "SagaEditor/SceneEditing/SceneDocumentTransaction.h"
#include "SagaEditor/SceneEditing/SceneLayoutSelection.h"
#include "SagaEditor/SceneEditing/SceneSelectionIdentity.h"
#include "SagaEditor/Selection/SelectionManager.h"

#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTemporaryFile>

#include <array>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace SagaEditorLab
{
namespace
{
namespace fs = std::filesystem;

struct BatchOptions
{
    bool bulk = false;
    bool recovery = false;
};

ScenarioAdapterResult CopyScene(const QString& source, const fs::path& copy)
{
    if (!QFileInfo(source).isFile())
        return ScenarioAdapterResult::Failure("scene is missing or is not a regular file");

    std::error_code error;
    const auto bytes = SagaEditor::ReadDocumentBytes(fs::path(source.toStdU16String()), error);
    if (error) return ScenarioAdapterResult::Failure("cannot read scene: " + error.message());

    // TextDocument looks for a project above the scene when writing recovery files.
    // Keep recovery inside this run even if the temp directory is in a project.
    if (!SagaEditor::AtomicWriteDocument(copy.parent_path() / "Check.sagaproj", "{}",
                                         "editorlab-project", error) ||
        !SagaEditor::AtomicWriteDocument(copy, bytes, "editorlab-scene", error))
        return ScenarioAdapterResult::Failure("cannot create scene copy: " + error.message());
    return ScenarioAdapterResult::Success();
}

ScenarioAdapterResult VerifySavedCopy(const SagaEditor::SceneDocument& scene)
{
    const auto check = ReadSavedSceneState(&scene);
    if (!check.succeeded || !check.hasValue)
        return ScenarioAdapterResult::Failure(check.message);
    if (check.value != "matches")
        return ScenarioAdapterResult::Failure("saved copy mismatch: " +
            (check.message.empty() ? check.value : check.message));
    return ScenarioAdapterResult::Success();
}

ScenarioAdapterResult CheckRoundTrip(const fs::path& path, QJsonObject& row)
{
    row["stage"] = "load";
    SagaEditor::SceneDocument scene(path);
    if (!scene.Load())
    {
        const auto& issues = scene.Diagnostics();
        if (issues.empty()) return ScenarioAdapterResult::Failure("cannot load scene");
        row["code"] = QString::fromStdString(issues.front().code);
        return ScenarioAdapterResult::Failure(issues.front().message);
    }
    const auto initialCount = scene.Entities().size();
    row["sceneId"] = QString::fromStdString(scene.SceneId());
    row["entityCount"] = static_cast<qint64>(initialCount);

    const auto sceneId = scene.SceneId();
    const auto dimension = scene.Dimension();
    std::vector<SagaEditor::SceneEntityReadModel> expected;
    expected.reserve(initialCount + 2);
    expected.insert(expected.end(), scene.Entities().begin(), scene.Entities().end());

    row["stage"] = "create";
    SagaEditor::UndoRedoStack journal;
    SagaEditor::SceneDocumentTransaction transaction(scene, journal);
    const auto id = transaction.CreateEntityTree(std::nullopt, R"([
        {"name":"EditorLab Probe","components":[]},
        {"name":"EditorLab Lamp","parent":0,"components":[
            {"type":"Transform","position":[1,2,3],"rotation":[0,0,0,1],"scale":[1,1,1]}]}
    ])");
    if (!id || scene.Entities().size() != initialCount + 2)
        return ScenarioAdapterResult::Failure("creation did not add a parent and child");
    {
        const auto& root = scene.Entities()[initialCount];
        const auto& lamp = scene.Entities().back();
        if (root.entityId != *id || root.parentEntityId || lamp.parentEntityId != id ||
            root.name != "EditorLab Probe" || lamp.name != "EditorLab Lamp" ||
            !root.components.empty() || lamp.components.size() != 1 || !lamp.transform ||
            lamp.transform->position != std::array<double, 3>{1, 2, 3} ||
            lamp.transform->rotation != std::array<double, 4>{0, 0, 0, 1} ||
            lamp.transform->scale != std::array<double, 3>{1, 1, 1})
            return ScenarioAdapterResult::Failure("created hierarchy or child transform is wrong");
        expected.push_back(root);
        expected.push_back(lamp);
    }

    // Keep the original entities and the two new records in one ordered snapshot.
    const auto verify = [&](std::size_t count, bool dirty)
    {
        if (scene.SceneId() != sceneId || scene.Dimension() != dimension)
            return ScenarioAdapterResult::Failure("scene identity or dimension changed");
        if (scene.Snapshot().dirty != dirty)
            return ScenarioAdapterResult::Failure("unexpected unsaved changes flag");
        const bool hasTree = count != initialCount;
        const bool canRedo = !hasTree;
        if (journal.CanUndo() != hasTree || journal.CanRedo() != canRedo)
            return ScenarioAdapterResult::Failure("unexpected undo/redo state in the editor journal");
        if (scene.CanUndo() != hasTree || scene.CanRedo() != canRedo)
            return ScenarioAdapterResult::Failure("unexpected undo/redo state in the scene document");
        if ((scene.FindEntity(*id) != nullptr) != hasTree)
            return ScenarioAdapterResult::Failure("probe lookup disagrees with the scene history");
        return CompareSceneEntities(
            std::span<const SagaEditor::SceneEntityReadModel>(expected).first(count),
            scene.Entities());
    };
    const auto created = verify(expected.size(), true);
    if (!created.succeeded) return created;

    // Saving changes which state is clean. Undo and redo must still work on both sides.
    const auto replay = [&](bool saved)
    {
        row["stage"] = saved ? "undo_saved" : "undo";
        journal.Undo();
        const auto undone = verify(initialCount, saved);
        if (!undone.succeeded) return undone;

        row["stage"] = saved ? "redo_saved" : "redo";
        journal.Redo();
        return verify(expected.size(), !saved);
    };
    const auto beforeSave = replay(false);
    if (!beforeSave.succeeded) return beforeSave;

    row["stage"] = "save";
    if (scene.Save() != SagaEditor::DocumentSaveStatus::Saved)
        return ScenarioAdapterResult::Failure("cannot save the edited copy");
    const auto saved = verify(expected.size(), false);
    if (!saved.succeeded) return saved;
    const auto afterSave = replay(true);
    if (!afterSave.succeeded) return afterSave;

    row["stage"] = "reopen";
    const auto reopened = VerifySavedCopy(scene);
    if (!reopened.succeeded) return reopened;
    row["savedEntityCount"] = static_cast<qint64>(scene.Entities().size());
    return ScenarioAdapterResult::Success();
}

// Only called with the private copy after the ordinary round trip succeeds.
ScenarioAdapterResult CheckRecovery(const fs::path& path, QJsonObject& row)
{
    using SagaEditor::DocumentCloseStatus;
    using SagaEditor::DocumentRecoveryStatus;
    using SagaEditor::DocumentSaveStatus;
    using SagaEditor::SceneDocument;

    row["stage"] = "recovery_edit";
    std::error_code error;
    const auto savedBytes = SagaEditor::ReadDocumentBytes(path, error);
    if (error) return ScenarioAdapterResult::Failure("cannot read the saved copy");
    std::string savedHash;
    std::vector<SagaEditor::SceneEntityReadModel> expected;
    std::string sceneId;
    SagaEditor::SceneDimension dimension{};
    {
        SceneDocument editing(path);
        if (!editing.Load() || editing.Entities().empty() ||
            editing.Recovery().status != DocumentRecoveryStatus::None)
            return ScenarioAdapterResult::Failure("expected a saved copy without pending recovery");

        savedHash = editing.Snapshot().baseDiskHash;
        sceneId = editing.SceneId();
        dimension = editing.Dimension();
        expected = editing.Entities();
        // The round trip appended the lamp. Its generated id may have a suffix.
        const auto& lamp = expected.back();
        SagaEditor::UndoRedoStack journal;
        SagaEditor::SceneDocumentTransaction transaction(editing, journal);
        if (!lamp.parentEntityId || !transaction.RenameEntity(lamp.entityId, "Recovered Lamp") ||
            !transaction.SetParent(lamp.entityId, std::nullopt) ||
            editing.RequestClose() != DocumentCloseStatus::RequiresDecision)
            return ScenarioAdapterResult::Failure("cannot prepare two unsaved lamp edits");
        // Closing the document flushes even a second edit made inside the write interval.
    }

    const auto savedLamp = expected.back();
    auto recoveredLamp = savedLamp;
    recoveredLamp.name = "Recovered Lamp";
    recoveredLamp.parentEntityId.reset();
    const auto verify = [&](const SceneDocument& scene,
                            const SagaEditor::SceneEntityReadModel& lamp, bool dirty)
    {
        if (scene.SceneId() != sceneId || scene.Dimension() != dimension)
            return ScenarioAdapterResult::Failure("recovery changed scene identity or dimension");
        const auto close = dirty ? DocumentCloseStatus::RequiresDecision : DocumentCloseStatus::Closed;
        if (scene.Snapshot().dirty != dirty || scene.RequestClose() != close)
            return ScenarioAdapterResult::Failure("recovery produced an unexpected close or dirty state");
        expected.back() = lamp;
        return CompareSceneEntities(expected, scene.Entities());
    };

    row["stage"] = "recovery_open";
    {
        SceneDocument scene(path);
        if (!scene.Load() || scene.Snapshot().baseDiskHash != savedHash ||
            scene.Recovery().status != DocumentRecoveryStatus::Recoverable)
            return ScenarioAdapterResult::Failure("unsaved edits missing or saved copy changed");
        const auto opened = verify(scene, savedLamp, false);
        if (!opened.succeeded) return opened;

        row["stage"] = "recovery_restore";
        if (!scene.RecoverAsDirtyBuffer())
            return ScenarioAdapterResult::Failure("cannot restore the unsaved edits");
        const auto restored = verify(scene, recoveredLamp, true);
        if (!restored.succeeded) return restored;

        row["stage"] = "recovery_undo";
        if (!scene.Undo() || scene.CanUndo() || !scene.CanRedo())
            return ScenarioAdapterResult::Failure("recovery was not one undoable edit");
        const auto undone = verify(scene, savedLamp, false);
        if (!undone.succeeded) return undone;

        row["stage"] = "recovery_redo";
        if (!scene.Redo() || scene.CanRedo() || !scene.CanUndo())
            return ScenarioAdapterResult::Failure("cannot redo the recovered edit");
        const auto redone = verify(scene, recoveredLamp, true);
        if (!redone.succeeded) return redone;

        row["stage"] = "recovery_save";
        if (scene.Save() != DocumentSaveStatus::Saved || scene.Snapshot().dirty ||
            scene.Recovery().status != DocumentRecoveryStatus::None)
            return ScenarioAdapterResult::Failure("saving did not clear the recovery journal");
    }

    row["stage"] = "recovery_reopen";
    {
        SceneDocument scene(path);
        if (!scene.Load() || scene.Recovery().status != DocumentRecoveryStatus::None)
            return ScenarioAdapterResult::Failure("saved recovery is still pending on reopen");
        const auto reopened = verify(scene, recoveredLamp, false);
        if (!reopened.succeeded) return reopened;
        row["recoveryRestored"] = true;

        // A second writer restores the earlier file while a different local edit is pending.
        row["stage"] = "save_conflict";
        if (!scene.RenameEntity(savedLamp.entityId, "Local Lamp") ||
            !SagaEditor::AtomicWriteDocument(path, savedBytes, "editorlab-external", error))
            return ScenarioAdapterResult::Failure("cannot prepare an external edit");
        if (scene.Save() != DocumentSaveStatus::Conflict ||
            scene.Snapshot().externalChange != SagaEditor::DocumentExternalChangeState::Changed)
            return ScenarioAdapterResult::Failure("save did not preserve the conflicting edit");
        auto localLamp = recoveredLamp;
        localLamp.name = "Local Lamp";
        const auto local = verify(scene, localLamp, true);
        if (!local.succeeded) return local;
    }

    row["stage"] = "stale_recovery";
    SceneDocument latest(path);
    if (!latest.Load() || latest.Recovery().status != DocumentRecoveryStatus::StaleBase)
        return ScenarioAdapterResult::Failure("conflicting local edits were not kept as stale recovery");
    if (latest.RecoverAsDirtyBuffer() || latest.CanUndo() ||
        latest.Recovery().status != DocumentRecoveryStatus::StaleBase)
        return ScenarioAdapterResult::Failure("stale recovery was applied or discarded");
    const auto current = verify(latest, savedLamp, false);
    if (!current.succeeded) return current;
    if (SagaEditor::ReadDocumentBytes(path, error) != savedBytes || error)
        return ScenarioAdapterResult::Failure("the conflicting save changed the external file");
    row["conflictPreserved"] = true;
    row["stage"] = "recovery_complete";
    return ScenarioAdapterResult::Success();
}

constexpr int BulkLampCount = 256;

std::string BulkLampTree()
{
    QJsonArray tree;
    tree.append(QJsonObject{{"name", "EditorLab Row"}, {"components", QJsonArray{}}});
    for (int i = 0; i < BulkLampCount; ++i)
    {
        const QJsonObject transform{
            {"type", "Transform"}, {"position", QJsonArray{i, 0, 0}},
            {"rotation", QJsonArray{0, 0, 0, 1}}, {"scale", QJsonArray{1, 1, 1}}};
        tree.append(QJsonObject{{"name", QStringLiteral("Row Lamp %1").arg(i)},
                                {"parent", 0}, {"components", QJsonArray{transform}}});
    }
    return QJsonDocument(tree).toJson(QJsonDocument::Compact).toStdString();
}

ScenarioAdapterResult CheckBulk(const fs::path& path, QJsonObject& row)
{
    using SagaEditor::SceneEntityReadModel;
    constexpr std::size_t groupSize = BulkLampCount + 1;
    row["stage"] = "bulk_create";
    SagaEditor::SceneDocument scene(path);
    if (!scene.Load()) return ScenarioAdapterResult::Failure("cannot load the bulk edit copy");
    const auto original = scene.Entities();
    const auto sceneId = scene.SceneId();
    const auto dimension = scene.Dimension();
    SagaEditor::UndoRedoStack journal;
    SagaEditor::SceneDocumentTransaction edit(scene, journal);
    const auto root = edit.CreateEntityTree(std::nullopt, BulkLampTree());
    if (!root || scene.Entities().size() != original.size() + groupSize)
        return ScenarioAdapterResult::Failure("cannot create a row of lamps");

    // Keep one snapshot of the input. Only the generated rows vary between checks.
    const auto verify = [&](std::span<const SceneEntityReadModel> rows)
    {
        const std::span<const SceneEntityReadModel> actual(scene.Entities());
        if (scene.SceneId() != sceneId || scene.Dimension() != dimension ||
            actual.size() != original.size() + rows.size())
            return ScenarioAdapterResult::Failure("bulk edit changed the scene identity or count");
        const auto prefix = CompareSceneEntities(original, actual.first(original.size()));
        if (!prefix.succeeded) return prefix;
        return CompareSceneEntities(rows, actual.subspan(original.size()));
    };

    std::vector<SceneEntityReadModel> both;
    both.reserve(2 * groupSize);
    for (std::size_t i = 0; i < groupSize; ++i)
    {
        const auto& entity = scene.Entities()[original.size() + i];
        if (i == 0)
        {
            if (entity.entityId != *root || entity.parentEntityId)
                return ScenarioAdapterResult::Failure("invalid row root");
        }
        else if (entity.parentEntityId != root || !entity.transform ||
                 entity.transform->position != std::array<double, 3>{static_cast<double>(i - 1), 0, 0})
            return ScenarioAdapterResult::Failure("invalid lamp in row: " + entity.entityId);
        both.push_back(entity);
    }

    const auto created = verify(both);
    if (!created.succeeded) return created;
    row["stage"] = "bulk_duplicate";
    const auto copy = edit.DuplicateEntity(*root);
    if (!copy || *copy == *root || scene.Entities().size() != original.size() + 2 * groupSize)
        return ScenarioAdapterResult::Failure("duplicate did not create a second row");
    // New ids and the copy's root name are assigned by the editor. Every child
    // must keep its own components and point to the new parent.
    for (std::size_t i = 0; i < groupSize; ++i)
    {
        const auto& actual = scene.Entities()[original.size() + groupSize + i];
        auto expected = both[i];
        if (i == 0)
        {
            if (actual.name == expected.name)
                return ScenarioAdapterResult::Failure("duplicate reused the row name");
            expected.entityId = *copy;
            expected.name = actual.name;
        }
        else
        {
            if (actual.entityId == expected.entityId)
                return ScenarioAdapterResult::Failure("duplicate reused lamp id " + actual.entityId);
            expected.entityId = actual.entityId;
            expected.parentEntityId = *copy;
        }
        both.push_back(std::move(expected));
    }
    const auto duplicated = verify(both);
    if (!duplicated.succeeded) return duplicated;

    row["stage"] = "bulk_duplicate_undo";
    journal.Undo();
    const auto single = verify(std::span<const SceneEntityReadModel>(both).first(groupSize));
    if (!single.succeeded) return single;
    row["stage"] = "bulk_duplicate_redo";
    journal.Redo();
    const auto repeated = verify(both);
    if (!repeated.succeeded) return repeated;

    row["stage"] = "bulk_select";
    SagaEditor::SelectionManager selection;
    std::vector<SagaEditor::SelectableId> picks;
    std::vector<SceneEntityReadModel> survivors;
    for (std::size_t i = 0; i < both.size(); ++i)
    {
        // Pick alternating children in opposite rows. Keep both parents.
        const auto child = i % groupSize;
        if (child != 0 && child % 2 == i / groupSize)
            picks.push_back(SagaEditor::SceneSelectionId(sceneId, both[i].entityId));
        else
            survivors.push_back(both[i]);
    }
    selection.SetSelection(picks);
    if (selection.Count() != BulkLampCount || selection.GetAll() != picks ||
        selection.GetPrimary() != picks.front())
        return ScenarioAdapterResult::Failure("multi-selection lost ids, order or the primary pick");

    // Layout roots borrow the document's read model. Copy the ids before any mutation.
    const auto resolve = [&]
    {
        const auto resolved = SagaEditor::ResolveSceneLayoutSelection(scene, selection.GetAll());
        std::vector<std::string> ids;
        ids.reserve(resolved.roots.size());
        for (const auto* entity : resolved.roots) ids.push_back(entity->entityId);
        return ids;
    };
    const auto targets = resolve();
    if (targets.size() != picks.size())
        return ScenarioAdapterResult::Failure("some selected lamps did not resolve");
    for (std::size_t i = 0; i < targets.size(); ++i)
        if (SagaEditor::SceneSelectionId(sceneId, targets[i]) != picks[i])
            return ScenarioAdapterResult::Failure("selection resolved to the wrong lamp");
    row["bulkSelected"] = static_cast<qint64>(targets.size());

    row["stage"] = "bulk_delete";
    int changes = 0;
    const auto subscription = scene.SubscribeChanges([&changes] { ++changes; });
    const bool removed = edit.DeleteEntities(targets);
    scene.UnsubscribeChanges(subscription);
    row["bulkDeleteNotifications"] = changes;
    if (!removed || changes != 1)
        return ScenarioAdapterResult::Failure("bulk delete did not publish exactly one change");
    const auto deleted = verify(survivors);
    if (!deleted.succeeded) return deleted;

    row["stage"] = "bulk_undo";
    journal.Undo();
    const auto restored = verify(both);
    if (!restored.succeeded) return restored;
    if (resolve() != targets || !scene.CanRedo() || !journal.CanRedo())
        return ScenarioAdapterResult::Failure("undo lost selection identities or the redo step");

    row["stage"] = "bulk_reject";
    const auto revision = scene.Snapshot().inMemoryRevision;
    auto invalid = targets;
    invalid.emplace_back(); // An empty entity id must invalidate the whole batch.
    if (edit.DeleteEntities(std::move(invalid)) || scene.Snapshot().inMemoryRevision != revision ||
        !scene.CanRedo() || !journal.CanRedo())
        return ScenarioAdapterResult::Failure("refused batch changed the document or cleared redo");
    const auto unchanged = verify(both);
    if (!unchanged.succeeded) return unchanged;

    row["stage"] = "bulk_redo";
    journal.Redo();
    const auto redone = verify(survivors);
    if (!redone.succeeded) return redone;
    if (scene.CanRedo() || journal.CanRedo() || !scene.Snapshot().dirty)
        return ScenarioAdapterResult::Failure("bulk redo left an unexpected history or dirty state");

    row["stage"] = "bulk_save";
    if (scene.Save() != SagaEditor::DocumentSaveStatus::Saved)
        return ScenarioAdapterResult::Failure("cannot save bulk edits");
    row["stage"] = "bulk_reopen";
    const auto persisted = verify(survivors);
    if (!persisted.succeeded) return persisted;
    const auto reopened = VerifySavedCopy(scene);
    if (!reopened.succeeded) return reopened;
    row["bulkSavedEntityCount"] = static_cast<qint64>(scene.Entities().size());
    return ScenarioAdapterResult::Success();
}

ScenarioAdapterResult CheckScene(const QString& source, QJsonObject& row, BatchOptions options)
{
    row["stage"] = "copy";
    QTemporaryDir folder;
    if (!folder.isValid())
        return ScenarioAdapterResult::Failure("cannot create a temporary scene directory");
    const auto path = fs::path(folder.path().toStdU16String()) / "Check.sagascene";
    const auto copied = CopyScene(source, path);
    if (!copied.succeeded) return copied;

    // Both exercises start from the same source. Bulk edits use a separate
    // document so they cannot disturb the lamp or the recovery journal.
    const auto bulkPath = path.parent_path() / "Bulk.sagascene";
    if (options.bulk && !fs::copy_file(path, bulkPath))
        return ScenarioAdapterResult::Failure("cannot prepare the bulk edit copy");
    const auto checked = CheckRoundTrip(path, row);
    if (!checked.succeeded) return checked;
    if (options.bulk)
    {
        const auto bulk = CheckBulk(bulkPath, row);
        if (!bulk.succeeded) return bulk;
    }
    if (options.recovery) return CheckRecovery(path, row);
    return ScenarioAdapterResult::Success();
}

} // namespace

int RunSceneBatchCheck(const QStringList& arguments)
{
    if (arguments.size() < 3 || arguments.front() != "--report") return 2;
    const QString report = arguments.at(1);
    if (!report.endsWith(".json", Qt::CaseInsensitive) || QFileInfo::exists(report)) return 2;
    BatchOptions options;
    int firstScene = 2;
    while (firstScene < arguments.size() && arguments.at(firstScene).startsWith("--"))
    {
        const auto& flag = arguments.at(firstScene++);
        if (flag == "--bulk" && !options.bulk) options.bulk = true;
        else if (flag == "--recovery" && !options.recovery) options.recovery = true;
        else return 2;
    }
    const auto scenes = arguments.mid(firstScene);
    if (scenes.isEmpty()) return 2;
    for (const auto& source : scenes)
    {
        if (source.trimmed().isEmpty() || source.startsWith("--") ||
            QFileInfo(source).absoluteFilePath() == QFileInfo(report).absoluteFilePath())
            return 2;
    }

    // Publish only a complete report. Rename refuses to overwrite an existing file.
    QTemporaryFile output(report + ".XXXXXX");
    if (!output.open()) return 2;
    QJsonArray rows;
    int failed = 0;
    for (const auto& source : scenes)
    {
        QJsonObject row;
        row["source"] = source;
        ScenarioAdapterResult result;
        try
        {
            result = CheckScene(source, row, options);
        }
        catch (const std::exception& error)
        {
            result = ScenarioAdapterResult::Failure(error.what());
        }
        const auto verdict = result.succeeded ? ScenarioVerdict::Pass : ScenarioVerdict::Fail;
        row["verdict"] = QString::fromLatin1(ScenarioVerdictId(verdict));
        if (!result.succeeded)
        {
            ++failed;
            row["message"] = QString::fromStdString(result.message);
        }
        rows.append(row);
    }

    QJsonObject summary;
    summary["schemaVersion"] = 1;
    summary["check"] = "saga.lab.scene_round_trip";
    if (options.recovery) summary["recoveryRequested"] = true;
    if (options.bulk) summary["bulkRequested"] = true;
    summary["passed"] = static_cast<qint64>(rows.size()) - failed;
    summary["failed"] = failed;
    summary["scenes"] = rows;
    const auto bytes = QJsonDocument(summary).toJson();
    if (output.write(bytes) != bytes.size() || !output.flush()) return 2;
    output.close();
    if (!output.rename(report)) return 2;
    output.setAutoRemove(false);
    return failed == 0 ? 0 : 1;
}

} // namespace SagaEditorLab
