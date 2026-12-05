// SPDX-License-Identifier: MPL-2.0
#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/Diagnostics/EditorDiagnosticsService.h"
#include "SagaEditor/Project/ProjectManager.h"
#include "SagaEditor/Scripting/SagaScriptLanguageServiceSession.h"
#include "SagaEditor/VisualBlocks/ControlledBlockEditController.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>

namespace
{
namespace fs = std::filesystem;

class PassedProjectClient final : public SagaEditor::IProjectToolClient
{
public:
    SagaEditor::ProjectToolResult result;
    SagaEditor::ProjectToolResult Validate(const fs::path&) const override { return result; }
    SagaEditor::ProjectToolResult CreateStarterArena(
        const SagaEditor::ProjectTemplateRequest&) const override { return result; }
};

void Write(const fs::path& path, std::string_view value)
{
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary | std::ios::trunc) << value;
}
}

TEST(ControlledBlockEditControllerTests, PlansAppliesRejectsStaleAndSharesUndo)
{
    const auto root = fs::temp_directory_path() /
        ("saga-controlled-edit-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()));
    const auto projectPath = root / "Project.sagaproj";
    const auto scriptPath = root / "Scripts/ArenaRushGameMode.cs";
    const std::string source =
        "namespace ArenaRush; public sealed class ArenaRushGameMode { "
        "private const int EnergyCoreScore = 10; "
        "private const double EnergyCoreRespawnSeconds = 2.0; }\n";
    Write(projectPath, "{}\n");
    Write(root / "SagaPackage.lock", "{}\n");
    Write(scriptPath, source);
    auto client = std::make_shared<PassedProjectClient>();
    client->result.passed = true;
    client->result.project.projectId = "controlled-edit-project";
    client->result.project.displayName = "Controlled Edit";
    client->result.project.projectRoot = root;
    client->result.project.manifestPath = projectPath;
    client->result.project.sources = {
        {"scriptFolder", "scripts", "csharp", "Scripts", root / "Scripts"}};
    SagaEditor::EditorDocumentWorkspace workspace(client);
    ASSERT_TRUE(workspace.OpenProject(projectPath));
    ASSERT_EQ(workspace.Scripts().size(), 1u);
    SagaEditor::EditorDiagnosticsService diagnostics;
    SagaEditor::SagaScriptLanguageServiceSession language(workspace, diagnostics);
    language.Refresh();
    ASSERT_EQ(language.State(), SagaEditor::LanguageServiceState::Ready)
        << language.LastDiagnostic();
    SagaEditor::UndoRedoStack journal;
    SagaEditor::ControlledBlockEditController controller(language, journal);
    auto& document = *workspace.Scripts().front();
    const auto initialProjection = controller.AnalyzeProjection(document);
    ASSERT_TRUE(initialProjection.Succeeded()) << initialProjection.diagnostic;
    ASSERT_EQ(initialProjection.projection->EditableFields().size(), 2u);
    EXPECT_EQ(initialProjection.projection->EditableFields()[0].name, "EnergyCoreScore");
    EXPECT_EQ(initialProjection.projection->EditableFields()[0].valueType, "Int32");
    EXPECT_EQ(initialProjection.projection->EditableFields()[1].editValue, "2.0");
    ASSERT_EQ(initialProjection.projection->Roots().size(), 1u);
    EXPECT_EQ(initialProjection.projection->Roots()[0].Id(),
        "controlled://ArenaRush.ArenaRushGameMode");
    EXPECT_EQ(initialProjection.projection->Roots()[0].Children().size(), 2u);
    EXPECT_TRUE(initialProjection.projection->OpaqueRegions().empty());
    const auto invalid = controller.Plan(document,
        "field://ArenaRush.ArenaRushGameMode/EnergyCoreScore/initializer", "many");
    EXPECT_FALSE(invalid.accepted);
    EXPECT_EQ(controller.State(),
        SagaEditor::ControlledBlockEditState::SemanticRejected);
    const auto opaque = controller.Plan(document, "field://unsupported", "20");
    EXPECT_FALSE(opaque.accepted);
    EXPECT_EQ(controller.State(),
        SagaEditor::ControlledBlockEditState::OpaqueReadOnly);
    const auto score = controller.Plan(document,
        "field://ArenaRush.ArenaRushGameMode/EnergyCoreScore/initializer", "20");
    ASSERT_TRUE(score.accepted)
        << (score.diagnostics.empty() ? std::string{} : score.diagnostics.front());
    ASSERT_TRUE(controller.Apply(document, score)) << controller.Diagnostic();
    EXPECT_EQ(document.Text().find("EnergyCoreScore = 20"), source.find("EnergyCoreScore = 10"));
    EXPECT_NE(document.Text().find("EnergyCoreRespawnSeconds = 2.0"), std::string::npos);
    EXPECT_TRUE(document.Snapshot().dirty);
    language.Refresh();
    const auto editedProjection = controller.AnalyzeProjection(document);
    ASSERT_TRUE(editedProjection.Succeeded()) << editedProjection.diagnostic;
    ASSERT_EQ(editedProjection.projection->EditableFields().size(), 2u);
    EXPECT_EQ(editedProjection.projection->EditableFields()[0].value, "20");
    journal.Undo();
    EXPECT_EQ(document.Text(), source);
    journal.Redo();
    EXPECT_NE(document.Text().find("EnergyCoreScore = 20"), std::string::npos);

    const auto respawn = controller.Plan(document,
        "field://ArenaRush.ArenaRushGameMode/EnergyCoreRespawnSeconds/initializer", "2");
    ASSERT_TRUE(respawn.accepted);
    EXPECT_EQ(respawn.replacement, "2.0");
    ASSERT_TRUE(document.ReplaceText(document.Text() + "// custom\n"));
    EXPECT_FALSE(controller.Apply(document, respawn));
    EXPECT_EQ(controller.State(), SagaEditor::ControlledBlockEditState::StaleDocument);

    const auto external = controller.Plan(document,
        "field://ArenaRush.ArenaRushGameMode/EnergyCoreScore/initializer", "30");
    ASSERT_TRUE(external.accepted);
    Write(scriptPath, source + "// external\n");
    EXPECT_FALSE(controller.Apply(document, external));
    EXPECT_EQ(controller.State(), SagaEditor::ControlledBlockEditState::Conflict);
    language.Shutdown();
    fs::remove_all(root);
}

TEST(ControlledBlockEditControllerTests, ProjectsAndEditsAnyTypedConstantOfAnySource)
{
    const auto root = fs::temp_directory_path() /
        ("saga-controlled-general-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()));
    const auto projectPath = root / "Project.sagaproj";
    const std::string source =
        "namespace Game;\n"
        "public sealed class Lift {\n"
        "    private const float Speed = 2.5f;\n"
        "    private const bool Loops = true;\n"
        "    private const string Label = \"Floor\";\n"
        "    private const int Computed = 1 + 2;\n"
        "}\n";
    Write(projectPath, "{}\n");
    Write(root / "SagaPackage.lock", "{}\n");
    Write(root / "Scripts/Lift.cs", source);
    Write(root / "Scripts/Plain.cs", "namespace Game; public sealed class Plain { void Run() { } }\n");
    auto client = std::make_shared<PassedProjectClient>();
    client->result.passed = true;
    client->result.project.projectId = "controlled-general-project";
    client->result.project.displayName = "Controlled General";
    client->result.project.projectRoot = root;
    client->result.project.manifestPath = projectPath;
    client->result.project.sources = {
        {"scriptFolder", "scripts", "csharp", "Scripts", root / "Scripts"}};
    SagaEditor::EditorDocumentWorkspace workspace(client);
    ASSERT_TRUE(workspace.OpenProject(projectPath));
    ASSERT_EQ(workspace.Scripts().size(), 2u);
    SagaEditor::EditorDiagnosticsService diagnostics;
    SagaEditor::SagaScriptLanguageServiceSession language(workspace, diagnostics);
    language.Refresh();
    ASSERT_EQ(language.State(), SagaEditor::LanguageServiceState::Ready)
        << language.LastDiagnostic();
    SagaEditor::UndoRedoStack journal;
    SagaEditor::ControlledBlockEditController controller(language, journal);
    SagaEditor::CSharpSourceDocument* lift = nullptr;
    SagaEditor::CSharpSourceDocument* plain = nullptr;
    for (const auto& script : workspace.Scripts())
        (script->Snapshot().canonicalSourcePath.filename() == "Lift.cs" ? lift : plain) =
            script.get();
    ASSERT_NE(lift, nullptr);
    ASSERT_NE(plain, nullptr);

    const auto projection = controller.AnalyzeProjection(*lift);
    ASSERT_TRUE(projection.Succeeded()) << projection.diagnostic;
    const auto& fields = projection.projection->EditableFields();
    ASSERT_EQ(fields.size(), 3u);
    EXPECT_EQ(fields[0].fieldId, "field://Game.Lift/Speed/initializer");
    EXPECT_EQ(fields[0].valueType, "Single");
    EXPECT_EQ(fields[0].editValue, "2.5");
    EXPECT_EQ(fields[1].valueType, "Boolean");
    EXPECT_EQ(fields[2].valueType, "String");
    EXPECT_EQ(fields[2].editValue, "Floor");
    EXPECT_EQ(source.substr(fields[2].source.startByte,
        fields[2].source.endByte - fields[2].source.startByte), "\"Floor\"");

    const auto opaque = controller.AnalyzeProjection(*plain);
    ASSERT_TRUE(opaque.Succeeded()) << opaque.diagnostic;
    EXPECT_TRUE(opaque.projection->EditableFields().empty());
    EXPECT_TRUE(opaque.projection->Roots().empty());
    ASSERT_EQ(opaque.projection->OpaqueRegions().size(), 1u);

    struct Edit { const char* field; const char* value; const char* expected; };
    for (const Edit& edit : {
             Edit{"field://Game.Lift/Speed/initializer", "4", "Speed = 4.0f;"},
             Edit{"field://Game.Lift/Loops/initializer", "false", "Loops = false;"},
             // Non-ASCII UTF-8 (e-acute, Greek Omega) as byte escapes, so the
             // literal does not depend on the compiler's source code page.
             Edit{"field://Game.Lift/Label/initializer", "Caf\xC3\xA9 \xCE\xA9 \"A\"",
                  "Label = \"Caf\xC3\xA9 \xCE\xA9 \\\"A\\\"\";"}})
    {
        const auto plan = controller.Plan(*lift, edit.field, edit.value);
        ASSERT_TRUE(plan.accepted) << edit.field << ": " <<
            (plan.diagnostics.empty() ? controller.Diagnostic() : plan.diagnostics.front());
        ASSERT_TRUE(controller.Apply(*lift, plan)) << controller.Diagnostic();
        EXPECT_NE(lift->Text().find(edit.expected), std::string::npos) << lift->Text();
        language.Refresh();
    }
    // Everything outside the three initializers is untouched.
    EXPECT_NE(lift->Text().find("private const int Computed = 1 + 2;"), std::string::npos);
    const auto computed = controller.Plan(*lift,
        "field://Game.Lift/Computed/initializer", "5");
    EXPECT_FALSE(computed.accepted);
    EXPECT_EQ(controller.State(), SagaEditor::ControlledBlockEditState::OpaqueReadOnly);
    journal.Undo(); journal.Undo(); journal.Undo();
    EXPECT_EQ(lift->Text(), source);
    language.Shutdown();
    fs::remove_all(root);
}
