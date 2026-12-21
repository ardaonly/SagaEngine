// SPDX-License-Identifier: MPL-2.0
/// @file EditorLabSceneBatchTests.cpp
/// @brief End-to-end coverage for the headless batch operation and its JSON report.

#include "SagaEditorLab/Scenario/EditorHostScenarioRuntimeAdapter.h"
#include "SagaEditorLab/Scenario/SceneBatchCheck.h"

#include "SagaEditor/Project/SagaProjectKitClient.h"
#include "SagaEditor/SceneEditing/SceneDocument.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <gtest/gtest.h>

#include <filesystem>
#include <memory>
#include <optional>
#include <string>

namespace
{
using SagaEditorLab::RunSceneBatchCheck;

const QByteArray EmptyScene = R"({"schemaVersion":2,"sceneId":"main","entities":[]})";
const QByteArray OccupiedScene = R"({"schemaVersion":2,"sceneId":"room","entities":[
    {"entityId":"editorlab-probe","name":"EditorLab Probe","components":[]}
]})";

bool WriteInput(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::NewOnly) &&
        file.write(bytes) == bytes.size() && file.flush();
}

QByteArray ReadBytes(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    return file.readAll();
}

TEST(EditorLabSceneBatchTests, EditsOnlyCopiesAndHandlesAnExistingProbeName)
{
    QTemporaryDir folder;
    ASSERT_TRUE(folder.isValid());
    const auto empty = folder.filePath("Empty Scene.sagascene");
    const auto room = folder.filePath("Room.sagascene");
    const auto report = folder.filePath("batch results.json");
    ASSERT_TRUE(WriteInput(empty, EmptyScene));
    ASSERT_TRUE(WriteInput(room, OccupiedScene));

    ASSERT_EQ(RunSceneBatchCheck({"--report", report, empty, room}), 0);
    const auto summary = QJsonDocument::fromJson(ReadBytes(report)).object();
    EXPECT_EQ(summary.value("schemaVersion").toInt(), 1);
    EXPECT_FALSE(summary.contains("recoveryRequested"));
    EXPECT_FALSE(summary.contains("bulkRequested"));
    EXPECT_EQ(summary.value("passed").toInt(), 2);
    EXPECT_EQ(summary.value("failed").toInt(), 0);
    const auto rows = summary.value("scenes").toArray();
    ASSERT_EQ(rows.size(), 2);
    EXPECT_EQ(rows.at(0).toObject().value("source").toString(), empty);
    EXPECT_EQ(rows.at(0).toObject().value("entityCount").toInt(-1), 0);
    EXPECT_EQ(rows.at(0).toObject().value("savedEntityCount").toInt(), 2);
    const auto second = rows.at(1).toObject();
    EXPECT_EQ(second.value("sceneId").toString(), QStringLiteral("room"));
    EXPECT_EQ(second.value("entityCount").toInt(), 1);
    EXPECT_EQ(second.value("savedEntityCount").toInt(), 3);
    EXPECT_EQ(second.value("verdict").toString(), QStringLiteral("pass"));
    EXPECT_EQ(second.value("stage").toString(), QStringLiteral("reopen"));
    EXPECT_FALSE(second.contains("bulkBindings"));
    EXPECT_FALSE(second.contains("recoveryRestored"));
    EXPECT_FALSE(second.contains("conflictPreserved"));
    EXPECT_EQ(ReadBytes(empty), EmptyScene);
    EXPECT_EQ(ReadBytes(room), OccupiedScene);
    EXPECT_FALSE(QFileInfo::exists(folder.filePath(".saga")));
}

TEST(EditorLabSceneBatchTests, PreservesOriginal2DHierarchyWhenBothProbeIdsAreTaken)
{
    QTemporaryDir folder;
    ASSERT_TRUE(folder.isValid());
    const auto scene = folder.filePath("level.sagascene");
    const auto report = folder.filePath("results.json");
    const QByteArray input = R"({"schemaVersion":1,"sceneId":"level","dimension":"2D","entities":[
        {"entityId":"editorlab-probe","name":"Base","components":[]},
        {"entityId":"editorlab-lamp","name":"Original","parentEntityId":"editorlab-probe",
         "components":[{"type":"Transform","position":[7,8,0],"rotation":[0,0,0,1],"scale":[2,3,1]}]}
    ]})";
    ASSERT_TRUE(WriteInput(scene, input));
    const int result = RunSceneBatchCheck({"--report", report, scene});
    EXPECT_EQ(ReadBytes(scene), input);
    const auto rows = QJsonDocument::fromJson(ReadBytes(report)).object().value("scenes").toArray();
    ASSERT_EQ(rows.size(), 1);
    const auto row = rows.at(0).toObject();
    ASSERT_EQ(result, 0) << row.value("message").toString().toStdString();
    EXPECT_EQ(row.value("entityCount").toInt(), 2);
    EXPECT_EQ(row.value("savedEntityCount").toInt(), 4);
    EXPECT_EQ(row.value("stage").toString(), QStringLiteral("reopen"));
}

TEST(EditorLabSceneBatchTests, FailuresDoNotHideLaterScenes)
{
    QTemporaryDir folder;
    ASSERT_TRUE(folder.isValid());
    const auto missing = folder.filePath("missing.sagascene");
    const auto damaged = folder.filePath("broken.sagascene");
    const auto wrongType = folder.filePath("wrong-type.sagascene");
    const auto good = folder.filePath("good.sagascene");
    const auto report = folder.filePath("results.json");
    ASSERT_TRUE(WriteInput(damaged, "{"));
    ASSERT_TRUE(WriteInput(wrongType, R"({"schemaVersion":"bad"})"));
    ASSERT_TRUE(WriteInput(good, EmptyScene));

    ASSERT_EQ(RunSceneBatchCheck({"--report", report, missing, damaged, wrongType, good}), 1);
    const auto summary = QJsonDocument::fromJson(ReadBytes(report)).object();
    EXPECT_EQ(summary.value("passed").toInt(), 1);
    EXPECT_EQ(summary.value("failed").toInt(), 3);
    const auto rows = summary.value("scenes").toArray();
    ASSERT_EQ(rows.size(), 4);
    EXPECT_EQ(rows.at(0).toObject().value("stage").toString(), QStringLiteral("copy"));
    EXPECT_EQ(rows.at(1).toObject().value("stage").toString(), QStringLiteral("load"));
    EXPECT_EQ(rows.at(1).toObject().value("code").toString(), QStringLiteral("Scene.JsonInvalid"));
    EXPECT_FALSE(rows.at(2).toObject().value("message").toString().isEmpty());
    EXPECT_EQ(rows.at(3).toObject().value("verdict").toString(), QStringLiteral("pass"));
    EXPECT_FALSE(QFileInfo::exists(missing));
    EXPECT_EQ(ReadBytes(damaged), QByteArray("{"));
    EXPECT_EQ(ReadBytes(good), EmptyScene);
}

TEST(EditorLabSceneBatchTests, BadArgumentsAndReportCollisionsLeaveFilesAlone)
{
    QTemporaryDir folder;
    ASSERT_TRUE(folder.isValid());
    const auto scene = folder.filePath("main.sagascene");
    const auto report = folder.filePath("results.json");
    ASSERT_TRUE(WriteInput(scene, EmptyScene));
    EXPECT_EQ(RunSceneBatchCheck({}), 2);
    EXPECT_EQ(RunSceneBatchCheck({"--report", report}), 2);
    EXPECT_EQ(RunSceneBatchCheck({"--report", report, report}), 2);
    EXPECT_EQ(RunSceneBatchCheck({"--report", report, scene, "--unknown"}), 2);
    EXPECT_EQ(RunSceneBatchCheck({"--report", scene, scene}), 2);
    EXPECT_FALSE(QFileInfo::exists(report));
    ASSERT_TRUE(WriteInput(report, "keep"));
    EXPECT_EQ(RunSceneBatchCheck({"--report", report, scene}), 2);
    EXPECT_EQ(ReadBytes(report), QByteArray("keep"));
    EXPECT_EQ(ReadBytes(scene), EmptyScene);
}

TEST(EditorLabSceneBatchTests, RecoveryVerifiesBothEditsAndProtectsAnExternalVersion)
{
    QTemporaryDir folder;
    ASSERT_TRUE(folder.isValid());
    const auto source = folder.filePath("Workshop.sagascene");
    const auto report = folder.filePath("recovery.json");
    const QByteArray input = R"({"schemaVersion":2,"sceneId":"workshop","dimension":"2D",
        "entities":[{"entityId":"editorlab-lamp","name":"Existing","components":[]}]})";
    ASSERT_TRUE(WriteInput(source, input));

    const int result = RunSceneBatchCheck({"--report", report, "--recovery", source});
    EXPECT_EQ(ReadBytes(source), input);
    EXPECT_FALSE(QFileInfo::exists(folder.filePath(".saga")));
    const auto summary = QJsonDocument::fromJson(ReadBytes(report)).object();
    EXPECT_TRUE(summary.value("recoveryRequested").toBool());
    const auto rows = summary.value("scenes").toArray();
    ASSERT_EQ(rows.size(), 1);
    const auto row = rows.at(0).toObject();
    ASSERT_EQ(result, 0) << row.value("stage").toString().toStdString() << " "
                         << row.value("message").toString().toStdString();
    EXPECT_EQ(row.value("stage").toString(), QStringLiteral("recovery_complete"));
    EXPECT_TRUE(row.value("recoveryRestored").toBool());
    EXPECT_TRUE(row.value("conflictPreserved").toBool());
    EXPECT_EQ(row.value("savedEntityCount").toInt(), 3);
}

TEST(EditorLabSceneBatchTests, RecoveryLeavesTheSourceProjectJournalIntact)
{
    QTemporaryDir folder;
    ASSERT_TRUE(folder.isValid());
    const auto source = folder.filePath("Scene.sagascene");
    const auto report = folder.filePath("results.json");
    ASSERT_TRUE(WriteInput(folder.filePath("Project.sagaproj"), "{}"));
    ASSERT_TRUE(WriteInput(source, EmptyScene));
    const std::filesystem::path path(source.toStdU16String());
    QString journal;
    {
        SagaEditor::SceneDocument original(path);
        ASSERT_TRUE(original.Load());
        ASSERT_TRUE(original.CreateEntity("Unpublished", std::nullopt, "[]").has_value());
        journal = QString::fromStdU16String(original.Snapshot().recoveryReference.u16string());
    }
    const auto before = ReadBytes(journal);
    ASSERT_FALSE(before.isEmpty());

    const int result = RunSceneBatchCheck({"--report", report, "--recovery", source});
    EXPECT_EQ(ReadBytes(source), EmptyScene);
    EXPECT_EQ(ReadBytes(journal), before);
    EXPECT_EQ(result, 0);
    SagaEditor::SceneDocument reopened(path);
    ASSERT_TRUE(reopened.Load());
    EXPECT_TRUE(reopened.Entities().empty());
    ASSERT_TRUE(reopened.RecoverAsDirtyBuffer());
    ASSERT_EQ(reopened.Entities().size(), 1u);
    EXPECT_EQ(reopened.Entities().front().name, "Unpublished");
}

TEST(EditorLabSceneBatchTests, RecoverySkipsFailedLoadsAndChecksLaterScenes)
{
    QTemporaryDir folder;
    ASSERT_TRUE(folder.isValid());
    const auto broken = folder.filePath("broken.sagascene");
    const auto good = folder.filePath("good.sagascene");
    const auto report = folder.filePath("results.json");
    ASSERT_TRUE(WriteInput(broken, "{"));
    ASSERT_TRUE(WriteInput(good, OccupiedScene));
    ASSERT_EQ(RunSceneBatchCheck({"--report", report, "--recovery", broken, good}), 1);

    const auto summary = QJsonDocument::fromJson(ReadBytes(report)).object();
    EXPECT_EQ(summary.value("passed").toInt(), 1);
    EXPECT_EQ(summary.value("failed").toInt(), 1);
    const auto rows = summary.value("scenes").toArray();
    ASSERT_EQ(rows.size(), 2);
    EXPECT_EQ(rows.at(0).toObject().value("stage").toString(), QStringLiteral("load"));
    EXPECT_FALSE(rows.at(0).toObject().contains("recoveryRestored"));
    EXPECT_TRUE(rows.at(1).toObject().value("conflictPreserved").toBool());
    EXPECT_EQ(ReadBytes(broken), QByteArray("{"));
    EXPECT_EQ(ReadBytes(good), OccupiedScene);
}

TEST(EditorLabSceneBatchTests, RecoveryFlagNeedsScenesAndMustAppearOnceBeforeThem)
{
    QTemporaryDir folder;
    ASSERT_TRUE(folder.isValid());
    const auto report = folder.filePath("report.json");
    const auto source = folder.filePath("scene.sagascene");
    ASSERT_TRUE(WriteInput(source, EmptyScene));
    EXPECT_EQ(RunSceneBatchCheck({"--report", report, "--recovery"}), 2);
    EXPECT_EQ(RunSceneBatchCheck({"--report", report, source, "--recovery"}), 2);
    EXPECT_EQ(RunSceneBatchCheck({"--report", report, "--recovery", "--recovery", source}), 2);
    EXPECT_FALSE(QFileInfo::exists(report));
    EXPECT_EQ(ReadBytes(source), EmptyScene);
}

TEST(EditorLabSceneBatchTests, BulkDeletePublishesOnceAndKeepsExistingRows)
{
    QTemporaryDir folder;
    ASSERT_TRUE(folder.isValid());
    const auto scene = folder.filePath("Existing Row.sagascene");
    const auto report = folder.filePath("bulk.json");
    const QByteArray input = R"({"schemaVersion":1,"sceneId":"road","dimension":"2D","entities":[
        {"entityId":"editorlab-row","name":"EditorLab Row","components":[]},
        {"entityId":"row-lamp-0","name":"Row Lamp 0","parentEntityId":"editorlab-row","components":[]},
        {"entityId":"row-lamp-0-2","name":"Existing","components":[]}
    ]})";
    ASSERT_TRUE(WriteInput(scene, input));

    const int result = RunSceneBatchCheck({"--report", report, "--bulk", scene});
    EXPECT_EQ(ReadBytes(scene), input);
    EXPECT_FALSE(QFileInfo::exists(folder.filePath(".saga")));
    const auto summary = QJsonDocument::fromJson(ReadBytes(report)).object();
    EXPECT_TRUE(summary.value("bulkRequested").toBool());
    EXPECT_FALSE(summary.contains("recoveryRequested"));
    const auto rows = summary.value("scenes").toArray();
    ASSERT_EQ(rows.size(), 1);
    const auto row = rows.at(0).toObject();
    ASSERT_EQ(result, 0) << row.value("stage").toString().toStdString() << " "
                         << row.value("message").toString().toStdString();
    EXPECT_EQ(row.value("stage").toString(), QStringLiteral("bulk_reopen"));
    EXPECT_EQ(row.value("entityCount").toInt(), 3);
    EXPECT_EQ(row.value("savedEntityCount").toInt(), 5);
    EXPECT_EQ(row.value("bulkSelected").toInt(), 256);
    EXPECT_EQ(row.value("bulkDeleteNotifications").toInt(), 1);
    EXPECT_EQ(row.value("bulkSavedEntityCount").toInt(), 261);
    const auto bindings = row.value("bulkBindings").toArray();
    ASSERT_EQ(bindings.size(), 2);
    const auto first = bindings.at(0).toObject();
    const auto copy = bindings.at(1).toObject();
    EXPECT_EQ(first.value("inputActionId").toString(), QStringLiteral("EditorLab.Switch"));
    EXPECT_EQ(copy.value("inputActionId").toString(), QStringLiteral("EditorLab.Dim"));
    EXPECT_EQ(first.value("behaviorModuleId").toString(), QStringLiteral("behavior://project/lab-switch"));
    EXPECT_EQ(copy.value("behaviorModuleId").toString(), QStringLiteral("behavior://project/lab-dimmer"));
    EXPECT_NE(first.value("rowId").toString(), QStringLiteral("editorlab-row"));
    EXPECT_NE(first.value("rowId").toString(), copy.value("rowId").toString());
    EXPECT_NE(first.value("lampId").toString(), copy.value("lampId").toString());
    EXPECT_NE(first.value("targetAttachmentId").toString(), copy.value("targetAttachmentId").toString());
}

TEST(EditorLabSceneBatchTests, BulkBindsToFreshTargetsWhenTheSceneAlreadyOwnsBothIds)
{
    QTemporaryDir folder;
    ASSERT_TRUE(folder.isValid());
    const auto scene = folder.filePath("Switches.sagascene");
    const auto report = folder.filePath("bulk.json");
    const QByteArray input = R"({"schemaVersion":2,"sceneId":"street","entities":[
        {"entityId":"other","name":"Existing","components":[
            {"type":"BehaviorAttachment","attachmentId":"attachment://editorlab-row/lab-switch",
             "behaviorModuleId":"behavior://project/lab-switch","enabled":true,
             "requiredCapabilities":[],"instanceConfiguration":{"level":3}},
            {"type":"BehaviorAttachment","attachmentId":"attachment://editorlab-row/lab-dimmer",
             "behaviorModuleId":"behavior://project/lab-dimmer","enabled":true,
             "requiredCapabilities":[],"instanceConfiguration":{}}
        ]},
        {"entityId":"other-switch","name":"Existing switch","components":[
            {"type":"ScriptActionBinding","inputActionId":"OldSwitch","namedActionId":"Switch",
             "behaviorModuleId":"behavior://project/lab-switch",
             "targetAttachmentId":"attachment://editorlab-row/lab-switch"}
        ]}
    ]})";
    ASSERT_TRUE(WriteInput(scene, input));
    const auto result = RunSceneBatchCheck({"--report", report, "--bulk", scene});
    const auto rows = QJsonDocument::fromJson(ReadBytes(report)).object().value("scenes").toArray();
    ASSERT_EQ(rows.size(), 1);
    const auto row = rows.at(0).toObject();
    ASSERT_EQ(result, 0) << row.value("stage").toString().toStdString() << " "
                         << row.value("message").toString().toStdString();
    const auto bindings = row.value("bulkBindings").toArray();
    ASSERT_EQ(bindings.size(), 2);
    for (const auto& entry : bindings)
    {
        const auto target = entry.toObject().value("targetAttachmentId").toString();
        EXPECT_FALSE(target.isEmpty());
        EXPECT_FALSE(target.contains("{entity}"));
        EXPECT_NE(target, QStringLiteral("attachment://editorlab-row/lab-switch"));
        EXPECT_NE(target, QStringLiteral("attachment://editorlab-row/lab-dimmer"));
    }
    EXPECT_EQ(row.value("bulkSavedEntityCount").toInt(), 260);
    EXPECT_EQ(ReadBytes(scene), input);
}

TEST(EditorLabSceneBatchTests, ReopenDetectsRetargetingToTheOriginalInstanceOfTheSameModule)
{
    QTemporaryDir folder;
    ASSERT_TRUE(folder.isValid());
    const auto file = folder.filePath("Retarget.sagascene");
    const QByteArray input = R"({"schemaVersion":2,"sceneId":"switches","entities":[
        {"entityId":"source","name":"Row","components":[
            {"type":"BehaviorAttachment","attachmentId":"original","behaviorModuleId":"behavior://light",
             "enabled":true,"requiredCapabilities":[],"instanceConfiguration":{}}]},
        {"entityId":"copy","name":"Copied Row","components":[
            {"type":"BehaviorAttachment","attachmentId":"duplicate","behaviorModuleId":"behavior://light",
             "enabled":true,"requiredCapabilities":[],"instanceConfiguration":{}}]},
        {"entityId":"switch","parentEntityId":"copy","name":"Switch","components":[
            {"type":"ScriptActionBinding","inputActionId":"Toggle","namedActionId":"Toggle",
             "behaviorModuleId":"behavior://light","targetAttachmentId":"duplicate"}]}
    ]})";
    ASSERT_TRUE(WriteInput(file, input));
    const std::filesystem::path path(file.toStdU16String());
    SagaEditor::SceneDocument openScene(path);
    SagaEditor::SceneDocument external(path);
    ASSERT_TRUE(openScene.Load());
    ASSERT_TRUE(external.Load());
    ASSERT_TRUE(external.SetComponentProperty(
        "switch", "ScriptActionBinding", "targetAttachmentId", R"("original")"));
    ASSERT_EQ(external.Save(), SagaEditor::DocumentSaveStatus::Saved);
    ASSERT_EQ(openScene.Entities().size(), external.Entities().size());

    const auto state = SagaEditorLab::ReadSavedSceneState(&openScene);
    ASSERT_TRUE(state.succeeded && state.hasValue);
    EXPECT_EQ(state.value, "changed_on_disk");
    EXPECT_NE(state.message.find("entity 'switch'"), std::string::npos);
    EXPECT_NE(state.message.find("ScriptActionBinding"), std::string::npos);
    EXPECT_FALSE(openScene.Snapshot().dirty);
    EXPECT_FALSE(openScene.CanUndo());
}

TEST(EditorLabSceneBatchTests, BulkAndRecoveryUseIndependentCopiesInEitherFlagOrder)
{
    QTemporaryDir folder;
    ASSERT_TRUE(folder.isValid());
    const auto scene = folder.filePath("empty.sagascene");
    ASSERT_TRUE(WriteInput(scene, EmptyScene));
    for (bool bulkFirst : {true, false})
    {
        const auto report = folder.filePath(bulkFirst ? "one.json" : "two.json");
        const int result = RunSceneBatchCheck({"--report", report,
            bulkFirst ? "--bulk" : "--recovery", bulkFirst ? "--recovery" : "--bulk", scene});
        const auto rows = QJsonDocument::fromJson(ReadBytes(report)).object().value("scenes").toArray();
        ASSERT_EQ(rows.size(), 1);
        const auto row = rows.at(0).toObject();
        ASSERT_EQ(result, 0) << row.value("stage").toString().toStdString() << " "
                             << row.value("message").toString().toStdString();
        EXPECT_EQ(row.value("bulkSavedEntityCount").toInt(), 258);
        EXPECT_EQ(row.value("savedEntityCount").toInt(), 2);
        EXPECT_TRUE(row.value("recoveryRestored").toBool());
        EXPECT_TRUE(row.value("conflictPreserved").toBool());
        EXPECT_EQ(ReadBytes(scene), EmptyScene);
    }
    EXPECT_FALSE(QFileInfo::exists(folder.filePath(".saga")));
}

TEST(EditorLabSceneBatchTests, BulkContinuesAfterDamagedInputWithoutReportingFalseCounts)
{
    QTemporaryDir folder;
    ASSERT_TRUE(folder.isValid());
    const auto broken = folder.filePath("broken.sagascene");
    const auto good = folder.filePath("good.sagascene");
    const auto report = folder.filePath("bulk.json");
    ASSERT_TRUE(WriteInput(broken, "{"));
    ASSERT_TRUE(WriteInput(good, OccupiedScene));
    ASSERT_EQ(RunSceneBatchCheck({"--report", report, "--bulk", broken, good}), 1);
    const auto rows = QJsonDocument::fromJson(ReadBytes(report)).object().value("scenes").toArray();
    ASSERT_EQ(rows.size(), 2);
    EXPECT_EQ(rows.at(0).toObject().value("stage").toString(), QStringLiteral("load"));
    EXPECT_FALSE(rows.at(0).toObject().contains("bulkSelected"));
    EXPECT_FALSE(rows.at(0).toObject().contains("bulkSavedEntityCount"));
    EXPECT_FALSE(rows.at(0).toObject().contains("bulkBindings"));
    EXPECT_EQ(rows.at(1).toObject().value("bulkSavedEntityCount").toInt(), 259);
    EXPECT_EQ(ReadBytes(broken), QByteArray("{"));
    EXPECT_EQ(ReadBytes(good), OccupiedScene);
}

TEST(EditorLabSceneBatchTests, BulkRejectsMissingScenesRepeatedAndMisplacedFlags)
{
    QTemporaryDir folder;
    ASSERT_TRUE(folder.isValid());
    const auto report = folder.filePath("results.json");
    const auto scene = folder.filePath("main.sagascene");
    ASSERT_TRUE(WriteInput(scene, EmptyScene));
    EXPECT_EQ(RunSceneBatchCheck({"--report", report, "--bulk"}), 2);
    EXPECT_EQ(RunSceneBatchCheck({"--report", report, "--bulk", "--recovery"}), 2);
    EXPECT_EQ(RunSceneBatchCheck({"--report", report, "--bulk", "--bulk", scene}), 2);
    EXPECT_EQ(RunSceneBatchCheck({"--report", report, "--bulk", scene, "--recovery"}), 2);
    EXPECT_EQ(RunSceneBatchCheck({"--report", report, scene, "--bulk"}), 2);
    EXPECT_FALSE(QFileInfo::exists(report));
    EXPECT_EQ(ReadBytes(scene), EmptyScene);
}

class BatchProjectClient final : public SagaEditor::IProjectToolClient
{
public:
    mutable int validations = 0;
    mutable std::filesystem::path lastManifest;
    SagaEditor::ProjectToolResult result;

    SagaEditor::ProjectToolResult Validate(const std::filesystem::path& manifest) const override
    {
        ++validations;
        lastManifest = manifest;
        auto validated = result;
        validated.project.manifestPath = manifest;
        validated.project.projectRoot = manifest.parent_path();
        for (auto& source : validated.project.sources)
            source.absolutePath = manifest.parent_path() / source.relativePath;
        return validated;
    }

    SagaEditor::ProjectToolResult CreateStarterArena(
        const SagaEditor::ProjectTemplateRequest&) const override
    {
        ADD_FAILURE() << "Scene checks must not create a project";
        return {};
    }
};

class EditorLabProjectBatchTests : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_TRUE(folder.isValid());
        manifest = folder.filePath("My Game.sagaproj");
        report = folder.filePath("report.json");
        ASSERT_TRUE(WriteInput(manifest, "{}"));
        client->result.passed = true;
        client->result.project.projectId = "my-game";
        client->result.project.displayName = "My Game";
    }

    QJsonObject Summary() const
    {
        return QJsonDocument::fromJson(ReadBytes(report)).object();
    }

    QTemporaryDir folder;
    QString manifest;
    QString report;
    std::shared_ptr<BatchProjectClient> client = std::make_shared<BatchProjectClient>();
};

TEST_F(EditorLabProjectBatchTests, DirectoryChecksOnlyResolvedScenesInEditorOrder)
{
    const auto room = folder.filePath("Room.sagascene");
    const auto main = folder.filePath("Main.sagascene");
    ASSERT_TRUE(WriteInput(room, OccupiedScene));
    ASSERT_TRUE(WriteInput(main, EmptyScene));
    ASSERT_TRUE(WriteInput(folder.filePath("Not Listed.sagascene"), "{"));
    client->result.project.sources = {
        {"scene", "start", "scene", "Room.sagascene", {}},
        {"scriptFolder", "scripts", "csharp", "Scripts", {}},
        {"scene", "other", "scene", "Main.sagascene", {}},
    };

    ASSERT_EQ(RunSceneBatchCheck({"--report", report, "--project", folder.path(), "--recovery"},
                                 client), 0);
    ASSERT_EQ(client->validations, 1);
    EXPECT_EQ(client->lastManifest.filename(), std::filesystem::path("My Game.sagaproj"));
    const auto summary = Summary();
    EXPECT_EQ(summary.value("verdict").toString(), QStringLiteral("pass"));
    EXPECT_EQ(summary.value("project").toObject().value("projectId").toString(),
              QStringLiteral("my-game"));
    EXPECT_EQ(summary.value("passed").toInt(), 2);
    const auto rows = summary.value("scenes").toArray();
    ASSERT_EQ(rows.size(), 2);
    EXPECT_EQ(rows.at(0).toObject().value("projectSourceId").toString(), QStringLiteral("start"));
    EXPECT_EQ(rows.at(0).toObject().value("sceneId").toString(), QStringLiteral("room"));
    EXPECT_EQ(rows.at(0).toObject().value("relativePath").toString(), QStringLiteral("Room.sagascene"));
    EXPECT_EQ(rows.at(1).toObject().value("projectSourceId").toString(), QStringLiteral("other"));
    EXPECT_TRUE(rows.at(1).toObject().value("recoveryRestored").toBool());
    EXPECT_EQ(ReadBytes(room), OccupiedScene);
    EXPECT_EQ(ReadBytes(main), EmptyScene);
    EXPECT_EQ(ReadBytes(manifest), QByteArray("{}"));
    EXPECT_FALSE(QFileInfo::exists(folder.filePath(".saga")));
}

TEST_F(EditorLabProjectBatchTests, DamagedSceneDoesNotPreventBulkChecksOnLaterScenes)
{
    ASSERT_TRUE(WriteInput(folder.filePath("Broken.sagascene"), "{"));
    ASSERT_TRUE(WriteInput(folder.filePath("Valid.sagascene"), EmptyScene));
    client->result.project.sources = {
        {"scene", "first", "scene", "Broken.sagascene", {}},
        {"scene", "second", "scene", "Valid.sagascene", {}},
    };
    ASSERT_EQ(RunSceneBatchCheck({"--report", report, "--bulk", "--project", manifest}, client), 1);
    const auto summary = Summary();
    EXPECT_EQ(summary.value("verdict").toString(), QStringLiteral("fail"));
    EXPECT_EQ(summary.value("failed").toInt(), 1);
    EXPECT_EQ(summary.value("passed").toInt(), 1);
    const auto rows = summary.value("scenes").toArray();
    ASSERT_EQ(rows.size(), 2);
    EXPECT_EQ(rows.at(0).toObject().value("projectSourceId").toString(), QStringLiteral("first"));
    EXPECT_EQ(rows.at(0).toObject().value("stage").toString(), QStringLiteral("load"));
    EXPECT_EQ(rows.at(1).toObject().value("bulkSelected").toInt(), 256);
    EXPECT_EQ(rows.at(1).toObject().value("bulkBindings").toArray().size(), 2);
}

TEST_F(EditorLabProjectBatchTests, RejectedProjectReportsDiagnosticsAndIgnoresItsSources)
{
    client->result.passed = false;
    client->result.diagnostics = {
        {"Project.BadPath", "Invalid source path", "bad.sagascene"},
        {"Project.Missing", "Missing source", "missing.sagascene"},
    };
    client->result.project.sources = {{"scene", "unused", "scene", "Unused.sagascene", {}}};
    ASSERT_EQ(RunSceneBatchCheck({"--report", report, "--project", manifest}, client), 1);
    const auto summary = Summary();
    EXPECT_EQ(summary.value("verdict").toString(), QStringLiteral("fail"));
    EXPECT_TRUE(summary.value("scenes").toArray().isEmpty());
    const auto issues = summary.value("project").toObject().value("diagnostics").toArray();
    ASSERT_EQ(issues.size(), 2);
    EXPECT_EQ(issues.at(0).toObject().value("code").toString(), QStringLiteral("Project.BadPath"));
    EXPECT_EQ(issues.at(1).toObject().value("message").toString(), QStringLiteral("Missing source"));
}

TEST_F(EditorLabProjectBatchTests, NoResolvedScenesCannotPass)
{
    client->result.project.sources = {{"inputMap", "input", "inputMap", "data.json", {}}};
    ASSERT_EQ(RunSceneBatchCheck({"--report", report, "--project", manifest}, client), 1);
    const auto summary = Summary();
    EXPECT_EQ(summary.value("verdict").toString(), QStringLiteral("fail"));
    EXPECT_TRUE(summary.value("scenes").toArray().isEmpty());
    const auto issues = summary.value("project").toObject().value("diagnostics").toArray();
    ASSERT_EQ(issues.size(), 1);
    EXPECT_EQ(issues.at(0).toObject().value("code").toString(),
              QStringLiteral("EditorLab.Project.NoScenes"));
}

TEST_F(EditorLabProjectBatchTests, AmbiguousFolderNeverChoosesAnArbitraryManifest)
{
    ASSERT_TRUE(WriteInput(folder.filePath("Another.sagaproj"), "{}"));
    ASSERT_EQ(RunSceneBatchCheck({"--report", report, "--project", folder.path()}, client), 1);
    EXPECT_EQ(client->validations, 0);
    const auto issues = Summary().value("project").toObject().value("diagnostics").toArray();
    ASSERT_EQ(issues.size(), 1);
    EXPECT_EQ(issues.at(0).toObject().value("code").toString(),
              QStringLiteral("Project.Open.ManifestNotFound"));
}

TEST_F(EditorLabProjectBatchTests, InvalidCombinationsStopBeforeOpeningTheProject)
{
    EXPECT_EQ(RunSceneBatchCheck({"--report", report, "--project"}, client), 2);
    EXPECT_EQ(RunSceneBatchCheck({"--report", report, "--project", "--bulk"}, client), 2);
    EXPECT_EQ(RunSceneBatchCheck({"--report", report, "--project", manifest, "extra"}, client), 2);
    EXPECT_EQ(RunSceneBatchCheck({"--report", report, "--project", report}, client), 2);
    EXPECT_EQ(RunSceneBatchCheck(
        {"--report", report, "--project", manifest, "--project", manifest}, client), 2);
    EXPECT_FALSE(QFileInfo::exists(report));
    ASSERT_TRUE(WriteInput(report, "keep"));
    EXPECT_EQ(RunSceneBatchCheck({"--report", report, "--project", manifest}, client), 2);
    EXPECT_EQ(ReadBytes(report), QByteArray("keep"));
    EXPECT_EQ(client->validations, 0);
}

TEST(EditorLabSceneBatchTests, RetryRunsOnlyFailuresAndKeepsBothChecks)
{
    QTemporaryDir folder;
    ASSERT_TRUE(folder.isValid());
    const auto good = folder.filePath("Good.sagascene");
    const auto fixed = folder.filePath("Fixed.sagascene");
    const auto original = folder.filePath("first.json");
    const auto retry = folder.filePath("retry.json");
    ASSERT_TRUE(WriteInput(good, EmptyScene));
    ASSERT_EQ(RunSceneBatchCheck({"--report", original, "--bulk", "--recovery", good, fixed}), 1);
    const auto before = ReadBytes(original);
    EXPECT_EQ(QJsonDocument::fromJson(before).object().value("workingDirectory").toString(),
              QDir::currentPath());
    ASSERT_TRUE(QFile::remove(good));
    ASSERT_TRUE(WriteInput(fixed, OccupiedScene));

    ASSERT_EQ(RunSceneBatchCheck({"--report", retry, "--retry-failed", original}), 0);
    const auto summary = QJsonDocument::fromJson(ReadBytes(retry)).object();
    EXPECT_EQ(summary.value("retryOf").toString(), QFileInfo(original).absoluteFilePath());
    EXPECT_EQ(summary.value("passed").toInt(), 1);
    EXPECT_EQ(summary.value("failed").toInt(), 0);
    EXPECT_TRUE(summary.value("bulkRequested").toBool());
    EXPECT_TRUE(summary.value("recoveryRequested").toBool());
    const auto rows = summary.value("scenes").toArray();
    ASSERT_EQ(rows.size(), 1);
    const auto row = rows.at(0).toObject();
    EXPECT_EQ(row.value("source").toString(), fixed);
    EXPECT_EQ(row.value("bulkBindings").toArray().size(), 2);
    EXPECT_EQ(row.value("bulkSelected").toInt(), 256);
    EXPECT_TRUE(row.value("recoveryRestored").toBool());
    EXPECT_EQ(ReadBytes(original), before);
    EXPECT_EQ(ReadBytes(fixed), OccupiedScene);

    const auto unused = folder.filePath("unused.json");
    EXPECT_EQ(RunSceneBatchCheck({"--report", unused, "--retry-failed", retry}), 2);
    EXPECT_FALSE(QFileInfo::exists(unused));
}

TEST(EditorLabSceneBatchTests, RepeatedRetryUsesRecordedDirectoryAndShrinksTheFailureList)
{
    QTemporaryDir folder;
    ASSERT_TRUE(folder.isValid());
    const auto first = folder.filePath("first.json");
    const auto second = folder.filePath("second.json");
    const auto third = folder.filePath("third.json");
    const QJsonArray rows{
        QJsonObject{{"source", "A.sagascene"}, {"verdict", "fail"}},
        QJsonObject{{"source", "B.sagascene"}, {"verdict", "fail"}}};
    const QJsonObject previous{{"schemaVersion", 1}, {"check", "saga.lab.scene_round_trip"},
        {"workingDirectory", folder.path()}, {"passed", 0}, {"failed", 2}, {"scenes", rows}};
    ASSERT_TRUE(WriteInput(first, QJsonDocument(previous).toJson()));
    ASSERT_TRUE(WriteInput(folder.filePath("B.sagascene"), EmptyScene));
    ASSERT_EQ(RunSceneBatchCheck({"--report", second, "--retry-failed", first, "--recovery"}), 1);
    const auto partial = QJsonDocument::fromJson(ReadBytes(second)).object();
    EXPECT_EQ(partial.value("passed").toInt(), 1);
    EXPECT_EQ(partial.value("failed").toInt(), 1);

    ASSERT_TRUE(WriteInput(folder.filePath("A.sagascene"), OccupiedScene));
    ASSERT_EQ(RunSceneBatchCheck({"--report", third, "--retry-failed", second}), 0);
    const auto remaining = QJsonDocument::fromJson(ReadBytes(third)).object().value("scenes").toArray();
    ASSERT_EQ(remaining.size(), 1);
    EXPECT_EQ(remaining.at(0).toObject().value("sceneId").toString(), QStringLiteral("room"));
    EXPECT_TRUE(remaining.at(0).toObject().value("recoveryRestored").toBool());
}

TEST(EditorLabSceneBatchTests, RejectsInvalidReportsBeforePublishingAnyResult)
{
    QTemporaryDir folder;
    ASSERT_TRUE(folder.isValid());
    const auto first = folder.filePath("first.json");
    const auto retry = folder.filePath("retry.json");
    ASSERT_EQ(RunSceneBatchCheck({"--report", first, folder.filePath("missing.sagascene")}), 1);
    const auto previous = QJsonDocument::fromJson(ReadBytes(first)).object();
    int index = 0;
    const auto reject = [&](const QByteArray& contents)
    {
        const auto bad = folder.filePath(QStringLiteral("bad%1.json").arg(++index));
        ASSERT_TRUE(WriteInput(bad, contents));
        EXPECT_EQ(RunSceneBatchCheck({"--report", retry, "--retry-failed", bad}), 2);
        EXPECT_FALSE(QFileInfo::exists(retry));
        EXPECT_EQ(ReadBytes(bad), contents);
    };
    reject("{");
    const auto modify = [&](const QString& key, const QJsonValue& value)
    {
        auto changed = previous;
        changed[key] = value;
        reject(QJsonDocument(changed).toJson());
    };
    modify("schemaVersion", 2);
    modify("check", "another.check");
    modify("failed", 0);
    modify("passed", 1);
    modify("recoveryRequested", "true");
    modify("workingDirectory", "relative");
    modify("scenes", QJsonArray{QJsonObject{{"source", "A.sagascene"}, {"verdict", "unknown"}}});
}

TEST(EditorLabSceneBatchTests, RejectsMixedRetryArgumentsAndReportCollisions)
{
    QTemporaryDir folder;
    ASSERT_TRUE(folder.isValid());
    const auto first = folder.filePath("first.json");
    const auto retry = folder.filePath("retry.json");
    const auto collision = folder.filePath("missing.json");
    ASSERT_EQ(RunSceneBatchCheck({"--report", first, collision}), 1);
    const auto before = ReadBytes(first);
    EXPECT_EQ(RunSceneBatchCheck({"--report", retry, "--retry-failed"}), 2);
    EXPECT_EQ(RunSceneBatchCheck({"--report", retry, "--retry-failed", first, "extra"}), 2);
    EXPECT_EQ(RunSceneBatchCheck(
        {"--report", retry, "--retry-failed", first, "--retry-failed", first}), 2);
    EXPECT_EQ(RunSceneBatchCheck({"--report", first, "--retry-failed", first}), 2);
    EXPECT_EQ(RunSceneBatchCheck({"--report", collision, "--retry-failed", first}), 2);
    EXPECT_FALSE(QFileInfo::exists(collision));
    EXPECT_FALSE(QFileInfo::exists(retry));
    EXPECT_EQ(ReadBytes(first), before);
}

TEST_F(EditorLabProjectBatchTests, RetryUsesCurrentProjectOrderAndPathsForFailedReferences)
{
    client->result.project.sources = {
        {"scene", "a", "scene", "OldA.sagascene", {}},
        {"scene", "ok", "scene", "Good.sagascene", {}},
        {"scene", "b", "scene", "OldB.sagascene", {}},
    };
    ASSERT_TRUE(WriteInput(folder.filePath("Good.sagascene"), EmptyScene));
    ASSERT_EQ(RunSceneBatchCheck({"--report", report, "--project", folder.path()}, client), 1);
    ASSERT_EQ(Summary().value("failed").toInt(), 2);
    const auto before = ReadBytes(report);
    client->result.project.sources = {
        {"scene", "b", "scene", "NewB.sagascene", {}},
        {"scene", "ok", "scene", "Good.sagascene", {}},
        {"scene", "extra", "scene", "Added.sagascene", {}},
        {"scene", "a", "scene", "NewA.sagascene", {}},
    };
    ASSERT_TRUE(WriteInput(folder.filePath("NewA.sagascene"), EmptyScene));
    ASSERT_TRUE(WriteInput(folder.filePath("NewB.sagascene"), OccupiedScene));
    const auto retry = folder.filePath("retry.json");
    ASSERT_EQ(RunSceneBatchCheck({"--report", retry, "--retry-failed", report}, client), 0);
    EXPECT_EQ(client->validations, 2);
    const auto summary = QJsonDocument::fromJson(ReadBytes(retry)).object();
    EXPECT_EQ(summary.value("project").toObject().value("projectId").toString(),
              QStringLiteral("my-game"));
    const auto rows = summary.value("scenes").toArray();
    ASSERT_EQ(rows.size(), 2);
    EXPECT_EQ(rows.at(0).toObject().value("projectSourceId").toString(), QStringLiteral("b"));
    EXPECT_EQ(rows.at(0).toObject().value("sceneId").toString(), QStringLiteral("room"));
    EXPECT_EQ(rows.at(1).toObject().value("relativePath").toString(), QStringLiteral("NewA.sagascene"));
    EXPECT_EQ(ReadBytes(report), before);
}

TEST_F(EditorLabProjectBatchTests, ChangedProjectOrMissingAndAmbiguousReferencesCannotPass)
{
    auto& project = client->result.project;
    project.sources = {
        {"scene", "a", "scene", "A.sagascene", {}},
        {"scene", "b", "scene", "B.sagascene", {}},
    };
    ASSERT_EQ(RunSceneBatchCheck({"--report", report, "--project", manifest}, client), 1);
    ASSERT_EQ(Summary().value("failed").toInt(), 2);
    ASSERT_TRUE(WriteInput(folder.filePath("A.sagascene"), EmptyScene));
    ASSERT_TRUE(WriteInput(folder.filePath("B.sagascene"), OccupiedScene));
    const auto reject = [&](const QString& code)
    {
        const auto retry = folder.filePath(code + ".json");
        ASSERT_EQ(RunSceneBatchCheck({"--report", retry, "--retry-failed", report}, client), 1);
        const auto summary = QJsonDocument::fromJson(ReadBytes(retry)).object();
        EXPECT_EQ(summary.value("verdict").toString(), QStringLiteral("fail"));
        EXPECT_TRUE(summary.value("scenes").toArray().isEmpty());
        const auto issues = summary.value("project").toObject().value("diagnostics").toArray();
        ASSERT_EQ(issues.size(), 1);
        EXPECT_EQ(issues.at(0).toObject().value("code").toString(), code);
    };
    project.projectId = "other";
    reject("EditorLab.Project.IdChanged");
    project.projectId = "my-game";
    project.sources.pop_back();
    reject("EditorLab.Project.MissingSource");
    project.sources.push_back({"scene", "a", "scene", "B.sagascene", {}});
    reject("EditorLab.Project.AmbiguousSource");
}

TEST_F(EditorLabProjectBatchTests, MalformedProjectRetriesStopBeforeOpeningTheManifest)
{
    client->result.project.sources = {{"scene", "a", "scene", "A.sagascene", {}}};
    ASSERT_EQ(RunSceneBatchCheck({"--report", report, "--project", manifest}, client), 1);
    const auto retry = folder.filePath("retry.json");
    EXPECT_EQ(RunSceneBatchCheck(
        {"--report", retry, "--project", manifest, "--retry-failed", report}, client), 2);
    auto previous = Summary();
    const auto rows = previous.value("scenes").toArray();
    ASSERT_EQ(rows.size(), 1);
    previous["scenes"] = QJsonArray{rows.at(0), rows.at(0)};
    previous["failed"] = 2;
    const auto duplicate = folder.filePath("duplicate.json");
    ASSERT_TRUE(WriteInput(duplicate, QJsonDocument(previous).toJson()));
    EXPECT_EQ(RunSceneBatchCheck({"--report", retry, "--retry-failed", duplicate}, client), 2);
    previous = Summary();
    previous.remove("project");
    const auto incomplete = folder.filePath("incomplete.json");
    ASSERT_TRUE(WriteInput(incomplete, QJsonDocument(previous).toJson()));
    EXPECT_EQ(RunSceneBatchCheck({"--report", retry, "--retry-failed", incomplete}, client), 2);
    EXPECT_FALSE(QFileInfo::exists(retry));
    EXPECT_EQ(client->validations, 1);
}

TEST_F(EditorLabProjectBatchTests, RetryPreservesValidationErrorsAndDoesNotReplayStalePaths)
{
    client->result.project.sources = {{"scene", "a", "scene", "A.sagascene", {}}};
    ASSERT_EQ(RunSceneBatchCheck({"--report", report, "--project", manifest}, client), 1);
    ASSERT_TRUE(WriteInput(folder.filePath("A.sagascene"), EmptyScene));
    client->result.passed = false;
    client->result.diagnostics = {{"Project.BadPath", "Invalid source path", "A.sagascene"}};
    const auto retry = folder.filePath("retry.json");
    ASSERT_EQ(RunSceneBatchCheck({"--report", retry, "--retry-failed", report}, client), 1);
    const auto summary = QJsonDocument::fromJson(ReadBytes(retry)).object();
    EXPECT_TRUE(summary.value("scenes").toArray().isEmpty());
    const auto issues = summary.value("project").toObject().value("diagnostics").toArray();
    ASSERT_EQ(issues.size(), 1);
    EXPECT_EQ(issues.at(0).toObject().value("code").toString(), QStringLiteral("Project.BadPath"));
    const auto unused = folder.filePath("unused.json");
    EXPECT_EQ(RunSceneBatchCheck({"--report", unused, "--retry-failed", retry}, client), 2);
    EXPECT_FALSE(QFileInfo::exists(unused));
    EXPECT_EQ(client->validations, 2);
}
} // namespace
