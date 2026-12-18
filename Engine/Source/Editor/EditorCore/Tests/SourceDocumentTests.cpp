// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Documents/SourceDocuments.h"
#include "SagaEditor/Documents/SourceDocumentTransaction.h"
#include "SagaEditor/Commands/UndoRedoStack.h"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>

#ifndef SAGA_SOURCE_ROOT
#define SAGA_SOURCE_ROOT "."
#endif

namespace
{
std::filesystem::path TemporaryFile(std::string_view name, std::string_view bytes)
{
    const auto path = std::filesystem::temp_directory_path() /
        ("saga-" + std::string(name) + "-" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::ofstream output(path, std::ios::binary);
    output << bytes;
    return path;
}
}

TEST(SourceDocumentTests, CSharpDirtyBufferSurvivesInvalidMutationAndUndo)
{
    const auto path = TemporaryFile("script.cs", "public class Door {}\n");
    SagaEditor::CSharpSourceDocument document(path);
    ASSERT_TRUE(document.Load());
    ASSERT_TRUE(document.ReplaceText("public class Door { public void Open() {} }\n"));
    EXPECT_FALSE(document.ReplaceText(std::string("bad\0source", 10)));
    EXPECT_TRUE(document.Snapshot().dirty);
    EXPECT_TRUE(document.Undo());
    EXPECT_EQ(document.Text(), "public class Door {}\n");
    std::filesystem::remove(path);
}

TEST(SourceDocumentTests, InputMapRejectsDuplicateActionsAndBindings)
{
    const auto path = TemporaryFile("input.json", R"({"schemaVersion":1,"inputMapId":"game","actions":[]})");
    SagaEditor::InputMapDocument document(path);
    ASSERT_TRUE(document.Load());
    EXPECT_FALSE(document.ReplaceText(R"({"schemaVersion":1,"inputMapId":"game","actions":[{"actionId":"Interact","displayName":"Interact","runtimeRole":"Gameplay","bindings":[]},{"actionId":"Interact","displayName":"Again","runtimeRole":"Gameplay","bindings":[]}]})"));
    EXPECT_EQ(document.Diagnostics().front().code, "Input.ActionDuplicate");
    EXPECT_FALSE(document.Snapshot().dirty);
    std::filesystem::remove(path);
}

TEST(SourceDocumentTests, InputMapOpensEverySampleProjectsControls)
{
    // Moving with W A S D is an axis, and Coin Rush Arena keeps its keys in a
    // context: the editor opens those maps, as the game does.
    int found = 0;
    for (const char* sample : {"StarterArena", "CoinRushArena", "ArenaRush"})
    {
        const auto path = std::filesystem::path(SAGA_SOURCE_ROOT) / "Samples" / sample / "Input/Input.saga.json";
        if (!std::filesystem::exists(path)) continue;
        ++found;
        SagaEditor::InputMapDocument document(path);
        EXPECT_TRUE(document.Load()) << sample << ": "
            << (document.Diagnostics().empty() ? "" : document.Diagnostics().front().message);
    }
    EXPECT_GE(found, 2) << "the samples are found from " << SAGA_SOURCE_ROOT;
    const auto path = TemporaryFile("input.json", R"({"schemaVersion":1,"inputMapId":"game","actions":[]})");
    SagaEditor::InputMapDocument document(path);
    ASSERT_TRUE(document.Load());
    EXPECT_TRUE(document.ReplaceText(R"({"schemaVersion":1,"inputMapId":"game","contexts":[{"contextId":"Menu","priority":1,"enabled":false,"exclusive":true}],"actions":[{"actionId":"Move","valueType":"Axis2D","displayName":"Move","runtimeRole":"Gameplay","bindings":[{"control":"W","device":"Keyboard","displayName":"Keyboard W","direction":"PositiveY"},{"control":"LeftStick","device":"Gamepad","displayName":"Gamepad LeftStick","processor":{"deadZone":0.16}}]},{"actionId":"Pick","context":"Menu","displayName":"Pick","runtimeRole":"Gameplay","bindings":[{"control":"W","device":"Keyboard","displayName":"Keyboard W"}]}]})"))
        << "W in another context is no clash";
    EXPECT_FALSE(document.ReplaceText(R"({"schemaVersion":1,"inputMapId":"game","actions":[{"actionId":"Move","displayName":"Move","runtimeRole":"Gameplay","bindings":[],"speed":3}]})"));
    EXPECT_EQ(document.Diagnostics().front().code, "Input.ActionInvalid") << "an unknown field is still refused";
    std::filesystem::remove(path);
}

TEST(SourceDocumentTests, ProjectDocumentParticipatesInExplicitSave)
{
    const auto path = TemporaryFile("project.sagaproj", "{}\n");
    SagaEditor::ProjectDocument document(path);
    ASSERT_TRUE(document.Load());
    EXPECT_EQ(document.Snapshot().kind, SagaEditor::DocumentKind::Project);
    EXPECT_TRUE(document.Snapshot().canSave);
    ASSERT_TRUE(document.ReplaceText("{\"changed\":true}\n"));
    EXPECT_TRUE(document.Snapshot().dirty);
    EXPECT_EQ(document.Save(), SagaEditor::DocumentSaveStatus::Saved);
    EXPECT_FALSE(document.Snapshot().dirty);
    std::filesystem::remove(path);
}

TEST(SourceDocumentTests, ProvisionalTransactionRollsBackOrRecordsOneUndoAction)
{
    const auto path = TemporaryFile("controlled.cs", "public class Rules { const int Value = 10; }\n");
    SagaEditor::CSharpSourceDocument document(path);
    SagaEditor::UndoRedoStack journal;
    ASSERT_TRUE(document.Load());
    const auto originalRevision = document.Snapshot().inMemoryRevision;
    SagaEditor::CSharpDocumentTransaction transaction(document, journal);
    EXPECT_FALSE(transaction.ReplaceTextProvisional(
        "public class Rules { const int Value = 20; }\n",
        [](const auto&) { return false; }, "Edit Controlled Field"));
    EXPECT_EQ(document.Text(), "public class Rules { const int Value = 10; }\n");
    EXPECT_EQ(document.Snapshot().inMemoryRevision, originalRevision);
    EXPECT_FALSE(journal.CanUndo());
    EXPECT_FALSE(document.CanUndo());

    EXPECT_TRUE(transaction.ReplaceTextProvisional(
        "public class Rules { const int Value = 20; }\n",
        [](const auto& candidate) { return candidate.Text().find("20") != std::string::npos; },
        "Edit Controlled Field"));
    EXPECT_EQ(journal.GetUndoLabel(), "Edit Controlled Field");
    journal.Undo();
    EXPECT_EQ(document.Text(), "public class Rules { const int Value = 10; }\n");
    journal.Redo();
    EXPECT_EQ(document.Text(), "public class Rules { const int Value = 20; }\n");
    std::filesystem::remove(path);
}
