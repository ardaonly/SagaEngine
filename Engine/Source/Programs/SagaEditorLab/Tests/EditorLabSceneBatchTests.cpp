// SPDX-License-Identifier: MPL-2.0
/// @file EditorLabSceneBatchTests.cpp
/// @brief End-to-end coverage for the headless batch operation and its JSON report.

#include "SagaEditorLab/Scenario/SceneBatchCheck.h"

#include "SagaEditor/SceneEditing/SceneDocument.h"

#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <gtest/gtest.h>

#include <filesystem>
#include <optional>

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
} // namespace
