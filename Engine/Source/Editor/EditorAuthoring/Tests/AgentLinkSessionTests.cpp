// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/AgentLink/AgentLinkSession.h"
#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

namespace
{
namespace fs = std::filesystem;
using Json = nlohmann::json;

class FakeProjectClient final : public SagaEditor::IProjectToolClient
{
public:
    SagaEditor::ProjectToolResult result;
    SagaEditor::ProjectToolResult Validate(const fs::path&) const override { return result; }
    SagaEditor::ProjectToolResult CreateStarterArena(
        const SagaEditor::ProjectTemplateRequest&) const override { return result; }
};

void Write(const fs::path& path, std::string_view bytes)
{
    fs::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary);
    output << bytes;
}

std::string Read(const fs::path& path)
{
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

struct AgentLinkSessionTest : testing::Test
{
    const fs::path root = fs::temp_directory_path() /
        ("saga-agent-link-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::shared_ptr<FakeProjectClient> client = std::make_shared<FakeProjectClient>();
    SagaEditor::EditorDocumentWorkspace workspace{client};
    SagaEditor::UndoRedoStack journal;
    bool playing = false;
    std::vector<std::string> commands;
    std::unique_ptr<SagaEditor::AgentLinkSession> session;
    int nextId = 1;

    void SetUp() override
    {
        Write(root / "Project.sagaproj",
              R"({"scenes":[{"id":"main","kind":"scene","path":"Scenes/Main.sagascene"}]})");
        Write(root / "Scenes/Main.sagascene",
              R"({"schemaVersion":1,"sceneId":"main","entities":[{"entityId":"door","name":"Door","components":[{"type":"Transform","position":[0,0,0],"rotation":[0,0,0,1],"scale":[1,1,1]}]}]})");
        Write(root / "Scripts/Door.cs", "public class Door {}\n");
        auto& result = client->result;
        result.passed = true;
        result.project.projectId = "4c7b7d2e-6a1f-4f39-9d6b-5f3a2b1c0e9d";
        result.project.displayName = "Agent Fixture";
        result.project.projectRoot = root;
        result.project.manifestPath = root / "Project.sagaproj";
        result.project.sources = {
            {"scene", "main", "scene", "Scenes/Main.sagascene", root / "Scenes/Main.sagascene"},
            {"scriptFolder", "scripts", "csharp", "Scripts", root / "Scripts"},
        };
        ASSERT_TRUE(workspace.OpenProject(root));
        SagaEditor::AgentLinkHooks hooks;
        hooks.isPlaying = [this] { return playing; };
        hooks.runCommand = [this](const std::string& id) { commands.push_back(id); return true; };
        hooks.problems = [] { return std::vector<SagaEditor::AgentLinkProblem>{{"error", "play", "Boom", "Scripts/Door.cs", 3}}; };
        session = std::make_unique<SagaEditor::AgentLinkSession>(workspace, journal, hooks);
    }

    void TearDown() override
    {
        session.reset();
        workspace.Close();
        std::error_code ignored;
        fs::remove_all(root, ignored);
    }

    Json Send(const Json& message)
    {
        const auto reply = session->HandleMessage(message.dump());
        return reply.empty() ? Json() : Json::parse(reply);
    }

    Json Request(const std::string& method, Json params = Json::object())
    {
        return Send({{"jsonrpc", "2.0"}, {"id", nextId++}, {"method", method}, {"params", std::move(params)}});
    }

    /// The tool's answer: its result, with isError.
    Json Call(const std::string& tool, Json arguments = Json::object())
    {
        const auto reply = Request("tools/call", {{"name", tool}, {"arguments", std::move(arguments)}});
        EXPECT_TRUE(reply.contains("result")) << reply.dump();
        return reply.value("result", Json::object());
    }

    static std::string Text(const Json& result)
    {
        return result["content"][0]["text"].get<std::string>();
    }

    SagaEditor::SceneDocument& Scene() { return *workspace.ActiveScene(); }
};
} // namespace

TEST_F(AgentLinkSessionTest, IntroducesItselfAndListsItsTools)
{
    const auto hello = Request("initialize", {{"protocolVersion", "2025-06-18"},
                                              {"clientInfo", {{"name", "claude-code"}, {"version", "2"}}},
                                              {"capabilities", Json::object()}});
    ASSERT_TRUE(hello.contains("result")) << hello.dump();
    EXPECT_EQ(hello["result"]["protocolVersion"], "2025-06-18");
    EXPECT_EQ(hello["result"]["serverInfo"]["name"], "saga-editor");
    EXPECT_TRUE(hello["result"]["capabilities"].contains("tools"));
    EXPECT_FALSE(hello["result"]["instructions"].get<std::string>().empty());
    EXPECT_EQ(session->ClientName(), "claude-code");

    const auto unknownVersion = Request("initialize", {{"protocolVersion", "1999-01-01"}});
    EXPECT_EQ(unknownVersion["result"]["protocolVersion"], "2025-11-25") << "Saga answers with its newest";

    EXPECT_TRUE(Send({{"jsonrpc", "2.0"}, {"method", "notifications/initialized"}}).is_null())
        << "a notification gets no reply";
    EXPECT_EQ(Request("ping")["result"], Json::object());

    const auto list = Request("tools/list");
    ASSERT_TRUE(list["result"]["tools"].is_array());
    bool create = false;
    for (const auto& tool : list["result"]["tools"])
    {
        EXPECT_EQ(tool["inputSchema"]["type"], "object") << tool["name"];
        if (tool["name"] == "saga_create_object") create = true;
    }
    EXPECT_TRUE(create);
}

TEST_F(AgentLinkSessionTest, BadMessagesGetErrorsNotCrashes)
{
    EXPECT_EQ(Json::parse(session->HandleMessage("{not json"))["error"]["code"], -32700);
    EXPECT_EQ(Request("no/such/method")["error"]["code"], -32601);
    EXPECT_EQ(Request("tools/call", {{"name", "saga_format_disk"}})["error"]["code"], -32602);
    const auto missing = Call("saga_create_object", {{"position", {1, 2}}});
    EXPECT_TRUE(missing["isError"].get<bool>());
    const auto huge = Call("saga_create_object", {{"name", "Far"}, {"position", {1e300, 0, 0}}});
    EXPECT_TRUE(huge["isError"].get<bool>());
    EXPECT_FALSE(journal.CanUndo()) << "a refused call changes nothing";
    EXPECT_EQ(Scene().Entities().size(), 1u);
}

TEST_F(AgentLinkSessionTest, ReadsTheProjectAndScene)
{
    const auto project = Call("saga_get_project");
    ASSERT_FALSE(project["isError"].get<bool>()) << Text(project);
    EXPECT_EQ(project["structuredContent"]["name"], "Agent Fixture");
    EXPECT_EQ(project["structuredContent"]["scenes"][0]["id"], "main");
    EXPECT_EQ(project["structuredContent"]["scripts"][0], "Door.cs");

    const auto scene = Call("saga_get_scene", {{"details", true}});
    ASSERT_FALSE(scene["isError"].get<bool>()) << Text(scene);
    EXPECT_EQ(scene["structuredContent"]["objects"][0]["id"], "door");
    EXPECT_EQ(scene["structuredContent"]["objects"][0]["transform"]["position"], Json::array({0, 0, 0}));

    const auto problems = Call("saga_get_problems");
    EXPECT_EQ(problems["structuredContent"]["problems"][0]["message"], "Boom");
}

TEST_F(AgentLinkSessionTest, EveryChangeIsAnUndoStep)
{
    const auto made = Call("saga_create_object", {{"name", "Lamp"}, {"kind", "Light"},
                                                  {"position", {1, 2, 3}}, {"rotationDegrees", {0, 90, 0}}});
    ASSERT_FALSE(made["isError"].get<bool>()) << Text(made);
    const auto id = made["structuredContent"]["objectId"].get<std::string>();
    const auto* lamp = Scene().FindEntity(id);
    ASSERT_NE(lamp, nullptr);
    ASSERT_TRUE(lamp->transform);
    EXPECT_DOUBLE_EQ(lamp->transform->position[1], 2.0);
    EXPECT_TRUE(journal.CanUndo());
    ASSERT_EQ(session->Changes().size(), 1u);

    const auto moved = Call("saga_update_object", {{"objectId", id}, {"name", "Big Lamp"}, {"scale", {2, 2, 2}}});
    ASSERT_FALSE(moved["isError"].get<bool>()) << Text(moved);
    EXPECT_EQ(Scene().FindEntity(id)->name, "Big Lamp");

    journal.Undo();
    journal.Undo();
    EXPECT_EQ(Scene().FindEntity(id)->name, "Lamp");
    journal.Undo();
    EXPECT_EQ(Scene().FindEntity(id), nullptr) << "Undo takes the agent's object away again";

    const auto deleted = Call("saga_delete_objects", {{"objectIds", Json::array({"door"})}});
    ASSERT_FALSE(deleted["isError"].get<bool>()) << Text(deleted);
    EXPECT_EQ(Scene().FindEntity("door"), nullptr);
    journal.Undo();
    EXPECT_NE(Scene().FindEntity("door"), nullptr);
}

TEST_F(AgentLinkSessionTest, ComponentsAndValuesGoThroughTheScene)
{
    const auto added = Call("saga_add_component", {{"objectId", "door"}, {"component", {{"type", "MeshRenderer"}}}});
    ASSERT_FALSE(added["isError"].get<bool>()) << Text(added);
    const auto object = Call("saga_get_object", {{"objectId", "door"}});
    bool hasShape = false;
    for (const auto& component : object["structuredContent"]["components"])
        hasShape = hasShape || component["type"] == "MeshRenderer";
    EXPECT_TRUE(hasShape);
    const auto transform = Call("saga_add_component", {{"objectId", "door"}, {"component", {{"type", "Transform"}}}});
    EXPECT_TRUE(transform["isError"].get<bool>());
    const auto missing = Call("saga_set_property", {{"objectId", "ghost"}, {"componentType", "DirectionalLight"},
                                                    {"property", "intensity"}, {"value", 2}});
    EXPECT_TRUE(missing["isError"].get<bool>());
}

TEST_F(AgentLinkSessionTest, ScriptsStayInTheProjectScriptFolder)
{
    for (const auto* name : {"../Engine.cs", "Sub/Door.cs", "C:\\Saga\\Engine.cs", "/etc/passwd", "Door.txt", ".cs"})
    {
        const auto result = Call("saga_write_script", {{"fileName", name}, {"text", "class X {}"}});
        EXPECT_TRUE(result["isError"].get<bool>()) << name;
    }
    EXPECT_FALSE(fs::exists(root / "Engine.cs"));
    EXPECT_FALSE(fs::exists(root / "Scripts/Sub"));

    const auto made = Call("saga_write_script", {{"fileName", "Spinner.cs"}, {"text", "public class Spinner {}\n"}});
    ASSERT_FALSE(made["isError"].get<bool>()) << Text(made);
    EXPECT_EQ(Read(root / "Scripts/Spinner.cs"), "public class Spinner {}\n");

    const auto changed = Call("saga_write_script", {{"fileName", "Door.cs"}, {"text", "public class Door { }\n"}});
    ASSERT_FALSE(changed["isError"].get<bool>()) << Text(changed);
    const auto read = Call("saga_read_script", {{"fileName", "Door.cs"}});
    EXPECT_EQ(read["structuredContent"]["text"], "public class Door { }\n");
    journal.Undo();
    EXPECT_EQ(Call("saga_read_script", {{"fileName", "Door.cs"}})["structuredContent"]["text"],
              "public class Door {}\n");
}

TEST_F(AgentLinkSessionTest, AddBehaviorMakesTheScriptAndAttachesIt)
{
    const auto result = Call("saga_add_behavior", {{"objectId", "door"}, {"name", "Door Opener"}});
    ASSERT_FALSE(result["isError"].get<bool>()) << Text(result);
    EXPECT_EQ(result["structuredContent"]["fileName"], "DoorOpener.cs");
    EXPECT_TRUE(fs::exists(root / "Scripts/DoorOpener.cs"));
    bool runs = false;
    for (const auto& component : Scene().FindEntity("door")->components)
        runs = runs || component.type == "BehaviorAttachment";
    EXPECT_TRUE(runs);
    const auto scripts = Call("saga_list_scripts");
    bool listed = false;
    for (const auto& script : scripts["structuredContent"]["scripts"])
        if (script["fileName"] == "DoorOpener.cs") listed = script["runBy"] == Json::array({"door"});
    EXPECT_TRUE(listed) << scripts.dump();
}

TEST_F(AgentLinkSessionTest, LookOnlyAndPlayKeepTheProjectAsItIs)
{
    session->SetReadOnly(true);
    for (const auto& name : session->ToolNames()) EXPECT_NE(name, "saga_create_object");
    const auto refused = Call("saga_create_object", {{"name", "Sneaky"}});
    EXPECT_TRUE(refused["isError"].get<bool>());
    EXPECT_FALSE(Call("saga_get_scene")["isError"].get<bool>()) << "reading still works";
    session->SetReadOnly(false);

    playing = true;
    EXPECT_TRUE(Call("saga_create_object", {{"name", "During Play"}})["isError"].get<bool>());
    EXPECT_TRUE(Call("saga_write_script", {{"fileName", "Late.cs"}, {"text", "class Late {}"}})["isError"].get<bool>());
    EXPECT_FALSE(Call("saga_stop")["isError"].get<bool>());
    EXPECT_EQ(commands.back(), "saga.command.world.stop");
    playing = false;
    EXPECT_FALSE(journal.CanUndo());
    EXPECT_EQ(Scene().Entities().size(), 1u);

    EXPECT_FALSE(Call("saga_play")["isError"].get<bool>());
    EXPECT_EQ(commands.back(), "saga.command.world.play");
}
