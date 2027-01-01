// SPDX-License-Identifier: MPL-2.0
/// @file EditorDocumentWorkspaceTestsSupport.h
/// @brief The fixtures and helpers the tests split out of EditorDocumentWorkspaceTests.cpp share.

#pragma once

#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"
#include "SagaEditor/Play/PlaySourceSnapshot.h"
#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/Kit/KitItems.h"
#include "SagaEditor/Kit/KitLibrary.h"
#include "SagaEditor/Kit/DrawingAppearance.h"
#include "SagaEditor/Kit/DrawingAssembly.h"
#include "SagaEditor/Kit/SagaAssets.h"
#include <gtest/gtest.h>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>

namespace EditorDocumentWorkspaceTestsSupport
{
namespace fs = std::filesystem;

class FakeProjectClient final : public SagaEditor::IProjectToolClient
{
public:
    SagaEditor::ProjectToolResult result;
    SagaEditor::ProjectToolResult Validate(const fs::path&) const override { return result; }
    SagaEditor::ProjectToolResult CreateStarterArena(
        const SagaEditor::ProjectTemplateRequest&) const override { return result; }
};

inline void Write(const fs::path& path, std::string_view bytes)
{
    fs::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary);
    output << bytes;
}

inline std::string Read(const fs::path& path)
{
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

inline fs::path FixtureRoot()
{
    const auto root = fs::temp_directory_path() /
        ("saga-editor-workspace-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(root);
    Write(root / "Project.sagaproj", "{}\n");
    Write(root / "Scenes/Main.sagascene",
        R"({"schemaVersion":1,"sceneId":"main","entities":[{"entityId":"root","name":"Root","components":[{"type":"Transform","position":[0,0,0],"rotation":[0,0,0,1],"scale":[1,1,1]}]}]})");
    Write(root / "Input/Input.saga.json",
        R"({"schemaVersion":1,"inputMapId":"main","actions":[]})");
    Write(root / "Scripts/Door.cs", "public class Door {}\n");
    Write(root / "Assets/Ground.asset.json", "{}\n");
    Write(root / "SagaPackage.lock", "{}\n");
    return root;
}

inline SagaEditor::ProjectToolResult ProjectResult(const fs::path& root)
{
    SagaEditor::ProjectToolResult result;
    result.passed = true;
    result.project.projectId = "8f21adcb-0085-4ef0-b54e-c1ed2501cf44";
    result.project.displayName = "Fixture";
    result.project.projectRoot = root;
    result.project.manifestPath = root / "Project.sagaproj";
    result.project.sources = {
        {"scene", "main", "scene", "Scenes/Main.sagascene", root / "Scenes/Main.sagascene"},
        {"inputMap", "main-input", "input-map", "Input/Input.saga.json", root / "Input/Input.saga.json"},
        {"scriptFolder", "scripts", "csharp", "Scripts", root / "Scripts"},
        {"asset", "ground", "primitive", "Assets/Ground.asset.json", root / "Assets/Ground.asset.json"},
    };
    return result;
}

struct ProjectDrawingTest : testing::Test
{
    const fs::path root = FixtureRoot();
    const fs::path file = root / "Content/Models/drawing.star/model.asset.json";
    const std::string id = "drawing.star";
    const std::string source = R"({
        "schemaVersion":2,"kind":"static-model","assetId":"drawing.star",
        "geometry":{"profile":{"layerId":"shape","pivot":[0,0],"closed":true,
            "points":[{"id":"p1","position":[-1,0]},{"id":"p2","position":[1,0]},{"id":"p3","position":[0,1]}]}},
        "material":{"baseColor":[1,0,0,1],"shaderDependency":"renderer.solid"},
        "provenance":{"license":"LicenseRef-Project","author":"Project author","origin":"Saga Studio drawing"}
    })";
    std::shared_ptr<FakeProjectClient> client = std::make_shared<FakeProjectClient>();
    SagaEditor::EditorDocumentWorkspace workspace{client};

    void SetUp() override
    {
        client->result = ProjectResult(root);
        Write(root / "Project.sagaproj", R"({"scenes":[{"id":"main","kind":"scene","path":"Scenes/Main.sagascene"}]})");
        ASSERT_TRUE(workspace.OpenProject(root));
        const auto problem = workspace.SaveDrawing(id, {}, source);
        ASSERT_TRUE(problem.empty()) << problem;
    }

    void TearDown() override { fs::remove_all(root); }
};

inline std::string WithModelId(std::string source, const std::string& id)
{
    source.replace(source.find("drawing.star"), std::string("drawing.star").size(), id);
    return source;
}

} // namespace EditorDocumentWorkspaceTestsSupport
