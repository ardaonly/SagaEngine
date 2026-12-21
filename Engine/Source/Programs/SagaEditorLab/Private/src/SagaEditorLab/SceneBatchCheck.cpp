// SPDX-License-Identifier: MPL-2.0
/// @file SceneBatchCheck.cpp
/// @brief Exercise the editor document and undo journal without touching input scenes.

#include "SagaEditorLab/Scenario/SceneBatchCheck.h"
#include "SagaEditorLab/Scenario/EditorHostScenarioRuntimeAdapter.h"

#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/Documents/Document.h"
#include "SagaEditor/Project/ProjectManager.h"
#include "SagaEditor/SceneEditing/SceneDocumentTransaction.h"
#include "SagaEditor/SceneEditing/SceneLayoutSelection.h"
#include "SagaEditor/SceneEditing/SceneSelectionIdentity.h"
#include "SagaEditor/Scripting/NewBehavior.h"
#include "SagaEditor/Selection/SelectionManager.h"

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QTemporaryDir>
#include <QTemporaryFile>

#include <array>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <memory>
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

struct SceneInput
{
    QString source;
    QString projectSourceId;
    QString relativePath;
};

constexpr int SceneReportVersion = 1;
constexpr auto SceneReportCheck = "saga.lab.scene_round_trip";

struct RetryRequest
{
    QString manifest;
    QString projectId;
    QSet<QString> sourceIds;
    std::vector<SceneInput> files;
};

std::optional<RetryRequest> ReadFailedScenes(const QString& path, BatchOptions& options)
{
    QFile file(path);
    if (!QFileInfo(path).isFile() || !file.open(QIODevice::ReadOnly)) return std::nullopt;
    const auto report = QJsonDocument::fromJson(file.readAll()).object();
    if (file.error() != QFileDevice::NoError || report.value("schemaVersion").toInt() != SceneReportVersion ||
        report.value("check").toString() != SceneReportCheck ||
        !report.value("scenes").isArray() ||
        (report.contains("bulkRequested") && !report.value("bulkRequested").isBool()) ||
        (report.contains("recoveryRequested") && !report.value("recoveryRequested").isBool()))
        return std::nullopt;

    RetryRequest request;
    const bool projectMode = report.contains("project");
    QDir directory;
    if (projectMode)
    {
        const auto project = report.value("project").toObject();
        request.manifest = QDir::fromNativeSeparators(project.value("manifest").toString());
        request.projectId = project.value("projectId").toString();
        if (!QDir::isAbsolutePath(request.manifest) || request.projectId.trimmed().isEmpty() ||
            report.value("verdict").toString() != "fail")
            return std::nullopt;
    }
    else
    {
        // Older reports only kept the path supplied on the command line.
        const auto base = report.value("workingDirectory");
        if (!base.isUndefined() && !QDir::isAbsolutePath(base.toString())) return std::nullopt;
        directory = QDir(base.toString(QDir::currentPath()));
    }

    int failed = 0;
    int passed = 0;
    QSet<QString> seen;
    const auto rows = report.value("scenes").toArray();
    for (const auto& value : rows)
    {
        const auto row = value.toObject();
        const auto source = row.value("source").toString();
        const auto id = row.value("projectSourceId").toString();
        if (source.trimmed().isEmpty() || source.startsWith("--")) return std::nullopt;
        if (projectMode)
        {
            if (id.trimmed().isEmpty() || seen.contains(id)) return std::nullopt;
            seen.insert(id);
        }
        else if (row.contains("projectSourceId") || row.contains("relativePath"))
            return std::nullopt;

        const auto verdict = row.value("verdict").toString();
        if (verdict == "pass")
        {
            ++passed;
            continue;
        }
        if (verdict != "fail") return std::nullopt;
        ++failed;
        if (projectMode)
            request.sourceIds.insert(id);
        else
            request.files.push_back({directory.absoluteFilePath(source), {}, {}});
    }

    if (failed == 0 || report.value("failed").toInt(-1) != failed ||
        report.value("passed").toInt(-1) != passed)
        return std::nullopt;

    options.bulk = options.bulk || report.value("bulkRequested").toBool();
    options.recovery = options.recovery || report.value("recoveryRequested").toBool();
    return request;
}

std::vector<SceneInput> ResolveProjectScenes(
    const QString& input, std::shared_ptr<SagaEditor::IProjectToolClient> client, QJsonObject& project)
{
    project["source"] = input;
    QJsonArray diagnostics;
    try
    {
        SagaEditor::ProjectManager manager(std::move(client));
        if (!manager.OpenProject(fs::path(input.toStdU16String()).string()))
        {
            for (const auto& issue : manager.LastDiagnostics())
            {
                diagnostics.append(QJsonObject{
                    {"code", QString::fromStdString(issue.code)},
                    {"message", QString::fromStdString(issue.message)},
                    {"path", QString::fromStdU16String(issue.path.u16string())}});
            }
        }
        else
        {
            const auto& info = manager.GetCurrentProject();
            project["projectId"] = QString::fromStdString(info.projectId);
            project["manifest"] = QString::fromStdU16String(fs::path(info.manifestPath).u16string());
            std::vector<SceneInput> scenes;
            // Keep the same source order as EditorDocumentWorkspace. A project
            // reference id and the scene's own sceneId need not be identical.
            for (const auto& entry : info.sources)
            {
                if (entry.category != "scene") continue;
                scenes.push_back({QString::fromStdU16String(entry.absolutePath.u16string()),
                                  QString::fromStdString(entry.id),
                                  QString::fromStdU16String(entry.relativePath.generic_u16string())});
            }
            if (!scenes.empty()) return scenes;
            diagnostics.append(QJsonObject{{"code", "EditorLab.Project.NoScenes"},
                {"message", "The project has no resolved scenes to check."}});
        }
    }
    catch (const std::exception& error)
    {
        diagnostics.append(QJsonObject{{"code", "EditorLab.Project.OpenFailed"},
                                        {"message", QString::fromUtf8(error.what())}});
    }
    project["diagnostics"] = diagnostics;
    return {};
}

// Only the current project can supply paths. Resolve the whole selection before
// running any checks so a removed or ambiguous reference cannot yield a pass.
void SelectFailedProjectScenes(const RetryRequest& request, QJsonObject& project,
                               std::vector<SceneInput>& scenes)
{
    if (scenes.empty()) return; // Keep the project loader's diagnostics.
    const auto reject = [&](const QString& code, const QString& message)
    {
        project["diagnostics"] = QJsonArray{QJsonObject{{"code", code}, {"message", message}}};
        scenes.clear();
    };
    if (request.projectId != project.value("projectId").toString())
    {
        reject("EditorLab.Project.IdChanged", "The report belongs to a different project.");
        return;
    }

    auto pending = request.sourceIds;
    std::vector<SceneInput> selected;
    for (auto& scene : scenes)
    {
        if (!request.sourceIds.contains(scene.projectSourceId)) continue;
        if (!pending.remove(scene.projectSourceId))
        {
            reject("EditorLab.Project.AmbiguousSource",
                   QStringLiteral("Duplicate scene reference: %1").arg(scene.projectSourceId));
            return;
        }
        selected.push_back(std::move(scene));
    }
    if (!pending.isEmpty())
    {
        QStringList missing(pending.cbegin(), pending.cend());
        missing.sort();
        reject("EditorLab.Project.MissingSource",
               QStringLiteral("Missing scene references: %1").arg(missing.join(", ")));
        return;
    }
    scenes = std::move(selected);
}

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

using LampBehaviors = std::array<QJsonObject, 2>;

QJsonObject ComponentObject(const std::string& json)
{
    return QJsonDocument::fromJson(QByteArray::fromStdString(json)).object();
}

QJsonObject LampAction(const QJsonObject& attachment, std::size_t index)
{
    return QJsonObject{{"type", "ScriptActionBinding"},
                       {"inputActionId", index == 0 ? "EditorLab.Switch" : "EditorLab.Dim"},
                       {"namedActionId", index == 0 ? "Switch" : "Dim"},
                       {"behaviorModuleId", attachment.value("behaviorModuleId")},
                       {"targetAttachmentId", attachment.value("attachmentId")}};
}

// The first two switches target different behaviors on the same parent.
// Check the wiring independently before accepting editor-generated ids into the snapshot.
ScenarioAdapterResult CheckLampBindings(
    std::span<const SagaEditor::SceneEntityReadModel> group, const LampBehaviors& behaviors,
    QSet<QString>& attachments)
{
    if (group.size() <= behaviors.size() || group.front().components.size() != behaviors.size())
        return ScenarioAdapterResult::Failure("missing lamp switches or row behaviors");
    for (std::size_t i = 0; i < behaviors.size(); ++i)
    {
        const auto& component = group.front().components[i];
        const auto attachment = ComponentObject(component.canonicalProperties);
        const auto id = attachment.value("attachmentId").toString();
        auto expected = behaviors[i];
        expected["attachmentId"] = id;
        if (component.type != "BehaviorAttachment" || id.isEmpty() || id.contains("{entity}") ||
            attachments.contains(id) || attachment != expected)
            return ScenarioAdapterResult::Failure("invalid or reused behavior on " + group.front().entityId);
        attachments.insert(id);

        const auto& lamp = group[i + 1];
        if (lamp.components.size() != 2 || lamp.components.back().type != "ScriptActionBinding" ||
            ComponentObject(lamp.components.back().canonicalProperties) != LampAction(attachment, i))
            return ScenarioAdapterResult::Failure("wrong action or behavior target on " + lamp.entityId +
                                                  " (expected " + id.toStdString() + ")");
    }
    return ScenarioAdapterResult::Success();
}

std::string BulkLampTree(const LampBehaviors& behaviors)
{
    QJsonArray tree;
    tree.append(QJsonObject{{"name", "EditorLab Row"},
                            {"components", QJsonArray{behaviors[0], behaviors[1]}}});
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
    const LampBehaviors behaviors{
        ComponentObject(SagaEditor::NewBehaviorAttachmentJson(
            SagaEditor::PlanNewBehavior("Lab Switch", "{entity}"))),
        ComponentObject(SagaEditor::NewBehaviorAttachmentJson(
            SagaEditor::PlanNewBehavior("Lab Dimmer", "{entity}")))};
    const auto root = edit.CreateEntityTree(std::nullopt, BulkLampTree(behaviors));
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

    row["stage"] = "bulk_bind";
    // CreateEntityTree resolves placeholders and id collisions. Use the generated ids
    // from the snapshot because each edit rebuilds the document's read model.
    if (both.front().components.size() != behaviors.size())
        return ScenarioAdapterResult::Failure("cannot find row behaviors");
    for (std::size_t i = 0; i < behaviors.size(); ++i)
    {
        const auto& lamp = both[i + 1];
        const auto& component = both.front().components[i];
        const auto action = LampAction(ComponentObject(component.canonicalProperties), i);
        const auto json = QJsonDocument(action).toJson(QJsonDocument::Compact).toStdString();
        if (!edit.AddComponent(lamp.entityId, json))
            return ScenarioAdapterResult::Failure("cannot bind row switch " + lamp.entityId);
    }

    if (scene.Entities().size() != original.size() + groupSize)
        return ScenarioAdapterResult::Failure("binding switches changed the entity count");
    const auto group = std::span<const SceneEntityReadModel>(scene.Entities()).last(groupSize);
    QSet<QString> attachments;
    const auto bound = CheckLampBindings(group, behaviors, attachments);
    if (!bound.succeeded) return bound;
    for (std::size_t i = 1; i <= behaviors.size(); ++i)
        both[i].components.push_back(group[i].components.back());
    const auto wired = verify(both);
    if (!wired.succeeded) return wired;

    row["stage"] = "bulk_bind_undo";
    auto& lastSwitch = both[behaviors.size()].components;
    const auto lastBinding = lastSwitch.back();
    lastSwitch.pop_back();
    journal.Undo();
    const auto unbound = verify(both);
    if (!unbound.succeeded) return unbound;
    row["stage"] = "bulk_bind_redo";
    lastSwitch.push_back(lastBinding);
    journal.Redo();
    const auto rebound = verify(both);
    if (!rebound.succeeded) return rebound;

    row["stage"] = "bulk_duplicate";
    const auto copy = edit.DuplicateEntity(*root);
    if (!copy || *copy == *root || scene.Entities().size() != original.size() + 2 * groupSize)
        return ScenarioAdapterResult::Failure("duplicate did not create a second row");
    row["stage"] = "bulk_duplicate_bindings";
    const auto copiedBindings = CheckLampBindings(
        std::span<const SceneEntityReadModel>(scene.Entities()).last(groupSize), behaviors, attachments);
    if (!copiedBindings.succeeded) return copiedBindings;

    // Only the verified parent attachments and action targets use new identities.
    // Keep all other fields from the original row for the history and save checks.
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
            expected.components = actual.components;
        }
        else
        {
            if (actual.entityId == expected.entityId)
                return ScenarioAdapterResult::Failure("duplicate reused lamp id " + actual.entityId);
            expected.entityId = actual.entityId;
            expected.parentEntityId = *copy;
            if (i <= behaviors.size()) expected.components.back() = actual.components.back();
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
    // Alternating deletion must leave the first switch on the original row
    // and the second switch on the copy. The reopened model matched this one.
    QJsonArray bindings;
    for (std::size_t i = 0; i < behaviors.size(); ++i)
    {
        const auto& parent = both[i * groupSize];
        const auto& expected = both[i * groupSize + i + 1];
        const auto* lamp = scene.FindEntity(expected.entityId);
        if (!lamp || lamp->parentEntityId != parent.entityId || lamp->components.size() != 2)
            return ScenarioAdapterResult::Failure("missing saved switch " + expected.entityId);
        const auto action = ComponentObject(lamp->components.back().canonicalProperties);
        const auto target = ComponentObject(parent.components[i].canonicalProperties);
        if (action != LampAction(target, i))
            return ScenarioAdapterResult::Failure("saved switch targets the wrong behavior on " + lamp->entityId);
        bindings.append(QJsonObject{{"lampId", QString::fromStdString(lamp->entityId)},
                                    {"rowId", QString::fromStdString(parent.entityId)},
                                    {"inputActionId", action.value("inputActionId")},
                                    {"behaviorModuleId", action.value("behaviorModuleId")},
                                    {"targetAttachmentId", action.value("targetAttachmentId")}});
    }
    row["bulkBindings"] = bindings;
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

int RunSceneBatchCheck(const QStringList& arguments,
                       std::shared_ptr<SagaEditor::IProjectToolClient> projectClient)
{
    if (arguments.size() < 3 || arguments.front() != "--report") return 2;
    const QString report = arguments.at(1);
    if (!report.endsWith(".json", Qt::CaseInsensitive) || QFileInfo::exists(report)) return 2;
    BatchOptions options;
    QString projectPath;
    QString retryPath;
    int firstScene = 2;
    while (firstScene < arguments.size() && arguments.at(firstScene).startsWith("--"))
    {
        const auto& flag = arguments.at(firstScene++);
        if (flag == "--bulk" && !options.bulk) options.bulk = true;
        else if (flag == "--recovery" && !options.recovery) options.recovery = true;
        else if ((flag == "--project" || flag == "--retry-failed") &&
                 projectPath.isEmpty() && retryPath.isEmpty() && firstScene < arguments.size())
        {
            const auto& input = arguments.at(firstScene++);
            if (input.trimmed().isEmpty() || input.startsWith("--") ||
                QFileInfo(input).absoluteFilePath() == QFileInfo(report).absoluteFilePath())
                return 2;
            if (flag == "--project") projectPath = input;
            else retryPath = input;
        }
        else return 2;
    }
    const bool hasInput = !projectPath.isEmpty() || !retryPath.isEmpty();
    if (hasInput && firstScene != arguments.size()) return 2;
    if (!hasInput && firstScene == arguments.size()) return 2;

    std::optional<RetryRequest> retry;
    if (!retryPath.isEmpty())
    {
        retry = ReadFailedScenes(retryPath, options);
        if (!retry) return 2;
        projectPath = retry->manifest;
        if (!projectPath.isEmpty() &&
            QFileInfo(projectPath).absoluteFilePath() == QFileInfo(report).absoluteFilePath())
            return 2;
    }

    const bool projectMode = !projectPath.isEmpty();
    QJsonObject project;
    std::vector<SceneInput> scenes;
    if (projectMode)
    {
        scenes = ResolveProjectScenes(projectPath, std::move(projectClient), project);
        if (retry) SelectFailedProjectScenes(*retry, project, scenes);
    }
    else if (retry)
    {
        scenes = std::move(retry->files);
    }
    else
    {
        for (const auto& path : arguments.mid(firstScene))
            scenes.push_back({path, {}, {}});
    }

    for (const auto& scene : scenes)
    {
        if (scene.source.trimmed().isEmpty() || scene.source.startsWith("--") ||
            QFileInfo(scene.source).absoluteFilePath() == QFileInfo(report).absoluteFilePath())
            return 2;
    }

    // Publish only a complete report. Rename refuses to overwrite an existing file.
    QTemporaryFile output(report + ".XXXXXX");
    if (!output.open()) return 2;
    QJsonArray rows;
    int failed = 0;
    for (const auto& scene : scenes)
    {
        QJsonObject row;
        row["source"] = scene.source;
        if (projectMode)
        {
            row["projectSourceId"] = scene.projectSourceId;
            row["relativePath"] = scene.relativePath;
        }
        ScenarioAdapterResult result;
        try
        {
            result = CheckScene(scene.source, row, options);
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

    const bool passed = !scenes.empty() && failed == 0;
    QJsonObject summary;
    summary["schemaVersion"] = SceneReportVersion;
    summary["check"] = SceneReportCheck;
    if (!projectMode) summary["workingDirectory"] = QDir::currentPath();
    if (retry) summary["retryOf"] = QFileInfo(retryPath).absoluteFilePath();
    if (projectMode)
    {
        summary["project"] = project;
        const auto verdict = passed ? ScenarioVerdict::Pass : ScenarioVerdict::Fail;
        summary["verdict"] = QString::fromLatin1(ScenarioVerdictId(verdict));
    }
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
    return passed ? 0 : 1;
}

} // namespace SagaEditorLab
