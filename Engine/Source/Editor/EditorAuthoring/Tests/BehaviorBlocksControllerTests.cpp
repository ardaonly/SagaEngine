// SPDX-License-Identifier: MPL-2.0
#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/Diagnostics/EditorDiagnosticsService.h"
#include "SagaEditor/Project/ProjectManager.h"
#include "SagaEditor/Scripting/SagaScriptLanguageServiceSession.h"
#include "SagaEditor/VisualBlocks/BehaviorBlocksController.h"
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

// A stand-in for the script API, so the test needs no package graph.
constexpr std::string_view kStubs =
    "public sealed class Entity { public void Rotate(float x, float y, float z) { } "
    "public void Move(float x, float y, float z) { } }\n"
    "public abstract class SagaBehavior { protected Entity Self => new(); "
    "public virtual void OnStart() { } public virtual void OnUpdate(float deltaTime) { } }\n";

constexpr std::string_view kSpinner =
    "public sealed class Spinner : SagaBehavior\n"
    "{\n"
    "    private float turns = 0;\n"
    "\n"
    "    public override void OnUpdate(float deltaTime)\n"
    "    {\n"
    "        Self.Rotate(0, 90, 0);\n"
    "        if (turns > 3)\n"
    "        {\n"
    "            turns = 0;\n"
    "            Self.Rotate(0, 60 /* degrees */ * deltaTime, 0);\n"
    "        }\n"
    "        else\n"
    "        {\n"
    "            turns += 1;\n"
    "        }\n"
    "    }\n"
    "}\n";
}

TEST(BehaviorBlocksControllerTests, ProjectsBlocksAndEachEditIsOneUndoableCSharpChange)
{
    const auto root = fs::temp_directory_path() /
        ("saga-behavior-blocks-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const auto projectPath = root / "Project.sagaproj";
    Write(projectPath, "{}\n");
    Write(root / "SagaPackage.lock", "{}\n");
    Write(root / "Scripts/Spinner.cs", std::string(kSpinner) + std::string(kStubs));
    auto client = std::make_shared<PassedProjectClient>();
    client->result.passed = true;
    client->result.project.projectId = "behavior-blocks-project";
    client->result.project.displayName = "Behavior Blocks";
    client->result.project.projectRoot = root;
    client->result.project.manifestPath = projectPath;
    client->result.project.sources = {{"scriptFolder", "scripts", "csharp", "Scripts", root / "Scripts"}};
    SagaEditor::EditorDocumentWorkspace workspace(client);
    ASSERT_TRUE(workspace.OpenProject(projectPath));
    SagaEditor::EditorDiagnosticsService diagnostics;
    SagaEditor::SagaScriptLanguageServiceSession language(workspace, diagnostics);
    language.Refresh();
    ASSERT_EQ(language.State(), SagaEditor::LanguageServiceState::Ready) << language.LastDiagnostic();
    SagaEditor::UndoRedoStack journal;
    SagaEditor::BehaviorBlocksController controller(language, journal);
    auto& document = *workspace.Scripts().front();
    const auto original = document.Text();

    const auto projection = controller.Project(document);
    ASSERT_TRUE(projection.Succeeded()) << projection.diagnostic;
    ASSERT_EQ(projection.behaviors.size(), 1u);
    const auto& spinner = projection.behaviors.front();
    EXPECT_EQ(spinner.type, "Spinner");
    ASSERT_EQ(spinner.events.size(), 1u);
    EXPECT_EQ(spinner.events[0].label, "Every frame");
    EXPECT_EQ(spinner.events[0].kind, "event");
    ASSERT_EQ(spinner.events[0].blocks.size(), 2u);
    const auto& rotate = spinner.events[0].blocks[0];
    EXPECT_EQ(rotate.templateId, "motion.rotate");
    EXPECT_EQ(rotate.category, "Motion");
    ASSERT_EQ(rotate.inputs.size(), 3u);
    EXPECT_EQ(rotate.inputs[1].value, "90");
    EXPECT_TRUE(rotate.inputs[1].editable);
    EXPECT_FALSE(rotate.words.empty());
    EXPECT_FALSE(rotate.tokens.empty());
    const auto& branch = spinner.events[0].blocks[1];
    EXPECT_EQ(branch.templateId, "control.if-else");
    ASSERT_EQ(branch.inputs.size(), 1u);
    EXPECT_EQ(branch.inputs[0].kind, "Expression");
    EXPECT_EQ(branch.inputs[0].value, "turns > 3");
    ASSERT_EQ(branch.bodies.size(), 2u);
    EXPECT_EQ(branch.bodies[1].id, "Spinner/OnUpdate/1/e");
    ASSERT_EQ(branch.bodies[1].blocks.size(), 1u);
    EXPECT_EQ(branch.bodies[1].blocks[0].templateId, "variable.change");
    // One block for one job: adding and taking away are one block, picked by its word.
    ASSERT_EQ(branch.bodies[1].blocks[0].choices.size(), 2u);
    EXPECT_EQ(branch.bodies[1].blocks[0].choices[1].templateId, "variable.reduce");
    EXPECT_EQ(branch.bodies[1].blocks[0].choices[1].choice, "reduce");
    EXPECT_EQ(SagaEditor::FindBehaviorBlock(projection, "Spinner/OnUpdate/1/e/0"), &branch.bodies[1].blocks[0]);
    ASSERT_EQ(spinner.variables.size(), 1u);
    EXPECT_EQ(spinner.variables[0].id, "Spinner/@fields/turns");
    ASSERT_EQ(spinner.variables[0].inputs.size(), 1u);
    EXPECT_EQ(spinner.variables[0].inputs[0].value, "0");
    ASSERT_FALSE(projection.palette.empty());
    EXPECT_FALSE(projection.palette.front().words.empty());
    // What a block can read, nearest first, and the C# it copies as.
    ASSERT_EQ(branch.scope.size(), 2u);
    EXPECT_EQ(branch.scope[0].name, "deltaTime");
    EXPECT_EQ(branch.scope[0].kind, "parameter");
    EXPECT_EQ(branch.scope[1].name, "turns");
    EXPECT_EQ(branch.scope[1].type, "float");
    EXPECT_EQ(spinner.events[0].scope.size(), 2u);
    EXPECT_EQ(rotate.text, "Self.Rotate(0, 90, 0);");
    EXPECT_TRUE(rotate.note.empty());

    const auto* rate = SagaEditor::FindBehaviorBlock(projection, "Spinner/OnUpdate/1/1");
    ASSERT_NE(rate, nullptr);
    ASSERT_EQ(rate->templateId, "motion.spin");
    SagaEditor::BehaviorBlockOperation setRate{.kind = "setSlot", .blockId = rate->id, .value = "30", .slot = 1};
    ASSERT_EQ(controller.Apply(document, setRate), "");
    std::string expected(original);
    const auto amount = expected.find("60 /* degrees */");
    ASSERT_NE(amount, std::string::npos);
    expected.replace(amount, 2, "30");
    EXPECT_EQ(document.Text(), expected);
    journal.Undo();
    EXPECT_EQ(document.Text(), original);

    SagaEditor::BehaviorBlockOperation reduce{.kind = "swap", .blockId = "Spinner/OnUpdate/1/e/0",
        .templateId = "variable.reduce"};
    ASSERT_EQ(controller.Apply(document, reduce), "");
    EXPECT_NE(document.Text().find("            turns -= 1;\n"), std::string::npos) << document.Text();
    journal.Undo();
    EXPECT_EQ(document.Text(), original);

    SagaEditor::BehaviorBlockOperation setSpeed{.kind = "setSlot", .blockId = rotate.id, .value = "45", .slot = 1};
    EXPECT_EQ(controller.Apply(document, setSpeed), "");
    EXPECT_NE(document.Text().find("Self.Rotate(0, 45, 0);"), std::string::npos) << document.Text();
    EXPECT_EQ(journal.GetUndoLabel(), "Edit Blocks");

    SagaEditor::BehaviorBlockOperation addMove{.kind = "insert", .parentId = "Spinner/OnUpdate",
        .templateId = "motion.move"};
    EXPECT_EQ(controller.Apply(document, addMove), "");
    EXPECT_NE(document.Text().find("        Self.Move(0, 1, 0);\n"), std::string::npos) << document.Text();

    SagaEditor::BehaviorBlockOperation bad{.kind = "setSlot", .blockId = rotate.id, .value = "fast", .slot = 1};
    EXPECT_NE(controller.Apply(document, bad), "");

    SagaEditor::BehaviorBlockOperation addLives{.kind = "addVariable", .typeName = "Spinner", .name = "lives",
        .valueKind = "Number"};
    EXPECT_EQ(controller.Apply(document, addLives), "");
    EXPECT_NE(document.Text().find("    private float lives = 0;\n"), std::string::npos) << document.Text();

    SagaEditor::BehaviorBlockOperation addToElse{.kind = "insert", .parentId = "Spinner/OnUpdate/1/e",
        .templateId = "variable.change", .values = {"lives", "2"}, .index = 0};
    EXPECT_EQ(controller.Apply(document, addToElse), "");
    EXPECT_NE(document.Text().find("            lives += 2;\n            turns += 1;\n"), std::string::npos)
        << document.Text();

    SagaEditor::BehaviorBlockOperation duplicate{.kind = "duplicate", .blockId = "Spinner/OnUpdate/2"};
    EXPECT_EQ(controller.Apply(document, duplicate), "");
    EXPECT_NE(document.Text().find("        Self.Move(0, 1, 0);\n        Self.Move(0, 1, 0);\n"), std::string::npos)
        << document.Text();

    SagaEditor::BehaviorBlockOperation note{.kind = "setNote", .blockId = "Spinner/OnUpdate/0",
        .value = "Spin a quarter turn"};
    EXPECT_EQ(controller.Apply(document, note), "");
    EXPECT_NE(document.Text().find("        // Spin a quarter turn\n        Self.Rotate(0, 45, 0);\n"),
        std::string::npos) << document.Text();
    const auto noted = controller.Project(document);
    ASSERT_TRUE(noted.Succeeded()) << noted.diagnostic;
    const auto* spin = SagaEditor::FindBehaviorBlock(noted, "Spinner/OnUpdate/0");
    ASSERT_NE(spin, nullptr);
    EXPECT_EQ(spin->note, "Spin a quarter turn");

    // A copied block pastes back as the same C#, note included.
    SagaEditor::BehaviorBlockOperation paste{.kind = "paste", .parentId = "Spinner/OnUpdate/1/e",
        .value = spin->text};
    EXPECT_EQ(controller.Apply(document, paste), "");
    EXPECT_NE(document.Text().find("            turns += 1;\n            // Spin a quarter turn\n"
                                   "            Self.Rotate(0, 45, 0);\n"),
        std::string::npos) << document.Text();

    for (int step = 0; step < 7; ++step) journal.Undo();
    EXPECT_EQ(document.Text(), original);
    std::error_code error;
    fs::remove_all(root, error);
}
