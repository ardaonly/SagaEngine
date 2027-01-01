// SPDX-License-Identifier: MPL-2.0
#include "SagaEditor/VisualBlocks/ValuesPanel.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace
{
namespace fs = std::filesystem;
using Json = nlohmann::json;

Json ReadJson(const fs::path& path)
{
    std::ifstream input(path);
    std::stringstream text;
    text << input.rdbuf();
    return Json::parse(text.str());
}

void WriteText(const fs::path& path, const std::string& text)
{
    fs::create_directories(path.parent_path());
    std::ofstream(path) << text;
}

struct Project
{
    fs::path root;
    Project()
    {
        root = fs::temp_directory_path() / ("saga-values-" + std::to_string(::testing::UnitTest::GetInstance()->random_seed()) +
            "-" + ::testing::UnitTest::GetInstance()->current_test_info()->name());
        fs::remove_all(root);
        WriteText(root / "MyGame.sagaproj", R"({"displayName": "MyGame", "uiDocuments": []})");
    }
    ~Project() { fs::remove_all(root); }
};

const SagaEditor::ValuesPanelSwitch kPanel{"behavior://project/game-rules", "game"};
} // namespace

TEST(ValuesPanelTests, AWatchedValueGetsALineAndTheProjectGetsAScreenFile)
{
    Project project;
    const SagaEditor::WatchedValue speed{"behavior://project/door", "door", "speed", "speed"};
    ASSERT_EQ(SagaEditor::WatchValue(project.root, speed, kPanel), "");
    const auto manifest = ReadJson(project.root / "MyGame.sagaproj");
    ASSERT_EQ(manifest["uiDocuments"].size(), 1u);
    EXPECT_EQ(manifest["uiDocuments"][0]["kind"], "ui-config");
    EXPECT_EQ(manifest["uiDocuments"][0]["id"], "my-game.ui");
    EXPECT_EQ(manifest["displayName"], "MyGame") << "the rest of the project stays";

    const auto config = ReadJson(project.root / "Content/UI/runtime.ui.json");
    EXPECT_EQ(config["schemaVersion"], 2);
    EXPECT_EQ(config["screenId"], "my-game.ui");
    ASSERT_EQ(config["documents"].size(), 1u);
    EXPECT_EQ(config["documents"][0]["path"], "@saga/values.rml");
    EXPECT_EQ(config["documents"][0]["visibility"]["entityId"], "game");
    EXPECT_EQ(config["documents"][0]["visibility"]["stateKey"], SagaEditor::kValuesPanelKey);
    EXPECT_EQ(config["fonts"][0]["path"], "@saga/DejaVuSans.ttf");
    EXPECT_EQ(config["stylesheets"][0]["path"], "@saga/values.rcss");
    ASSERT_EQ(config["textBindings"].size(), 1u);
    EXPECT_EQ(config["textBindings"][0]["elementId"], "saga-value-1");
    EXPECT_EQ(config["textBindings"][0]["format"], "speed: {value}");
    EXPECT_EQ(config["textBindings"][0]["valueType"], "Double");
    EXPECT_TRUE(config["inputLabelBindings"].empty());

    // A second value takes the next line; the same one twice keeps its line.
    const SagaEditor::WatchedValue score{"behavior://project/game-rules", "game", "score", "score"};
    ASSERT_EQ(SagaEditor::WatchValue(project.root, score, kPanel), "");
    ASSERT_EQ(SagaEditor::WatchValue(project.root, speed, kPanel), "");
    auto again = ReadJson(project.root / "Content/UI/runtime.ui.json");
    ASSERT_EQ(again["textBindings"].size(), 2u);
    EXPECT_EQ(again["textBindings"][1]["elementId"], "saga-value-2");
    EXPECT_EQ(again["documents"].size(), 1u);
    EXPECT_EQ(SagaEditor::WatchedKeys(project.root, "behavior://project/door", "door"),
              std::vector<std::string>{"speed"});

    // Taking a value off frees its line for the next one.
    ASSERT_EQ(SagaEditor::UnwatchValue(project.root, speed), "");
    EXPECT_TRUE(SagaEditor::WatchedKeys(project.root, "behavior://project/door", "door").empty());
    ASSERT_EQ(SagaEditor::WatchValue(project.root, {"behavior://project/coin", "coin", "spin", "spin"}, kPanel), "");
    again = ReadJson(project.root / "Content/UI/runtime.ui.json");
    EXPECT_EQ(again["textBindings"][1]["elementId"], "saga-value-1");

    // With the last value off, the screen file and its name in the project go.
    ASSERT_EQ(SagaEditor::UnwatchValue(project.root, score), "");
    ASSERT_EQ(SagaEditor::UnwatchValue(project.root, {"behavior://project/coin", "coin", "spin", "spin"}), "");
    EXPECT_FALSE(fs::exists(project.root / "Content/UI/runtime.ui.json"));
    EXPECT_TRUE(ReadJson(project.root / "MyGame.sagaproj")["uiDocuments"].empty());
}

TEST(ValuesPanelTests, AProjectScreenKeepsItsOwnPartsAndThePanelHasEightLines)
{
    Project project;
    WriteText(project.root / "MyGame.sagaproj",
        R"({"uiDocuments": [{"id": "my.ui", "kind": "ui-config", "path": "UI/runtime.ui.json"}]})");
    WriteText(project.root / "UI/runtime.ui.json", R"({"schemaVersion": 2, "screenId": "my.ui",
        "documents": [{"documentId": "hud", "path": "hud.rml"}], "stylesheets": [{"path": "hud.rcss"}],
        "fonts": [{"family": "DejaVu Sans", "path": "Fonts/DejaVuSans.ttf"}],
        "textBindings": [{"documentId": "hud", "elementId": "time"}],
        "inputLabelBindings": [{"documentId": "hud", "elementId": "key"}]})");
    for (int line = 1; line <= SagaEditor::kValuesPanelLines; ++line)
        ASSERT_EQ(SagaEditor::WatchValue(project.root,
            {"behavior://project/door", "door", "value" + std::to_string(line), {}}, kPanel), "");
    EXPECT_NE(SagaEditor::WatchValue(project.root, {"behavior://project/door", "door", "ninth", {}}, kPanel), "");
    const auto config = ReadJson(project.root / "UI/runtime.ui.json");
    EXPECT_EQ(config["documents"].size(), 2u);
    EXPECT_EQ(config["fonts"].size(), 1u) << "a font of the panel's family is already there";
    EXPECT_EQ(config["inputLabelBindings"].size(), 1u);
    EXPECT_EQ(config["textBindings"].size(), 1u + SagaEditor::kValuesPanelLines);

    for (int line = 1; line <= SagaEditor::kValuesPanelLines; ++line)
        ASSERT_EQ(SagaEditor::UnwatchValue(project.root,
            {"behavior://project/door", "door", "value" + std::to_string(line), {}}), "");
    const auto after = ReadJson(project.root / "UI/runtime.ui.json");
    ASSERT_EQ(after["documents"].size(), 1u) << "the project's own screen stays";
    EXPECT_EQ(after["documents"][0]["documentId"], "hud");
    EXPECT_EQ(after["stylesheets"].size(), 1u);
    EXPECT_EQ(after["fonts"].size(), 1u);

    WriteText(project.root / "UI/runtime.ui.json", R"({"schemaVersion": 1, "screenId": "my.ui"})");
    EXPECT_NE(SagaEditor::WatchValue(project.root, {"behavior://project/door", "door", "speed", {}}, kPanel), "")
        << "the first screen format has no text bindings";
}

TEST(ValuesPanelTests, WhatTheGameSaysShowsAloneInTheMiddleAndTakesNoLine)
{
    Project project;
    const SagaEditor::WatchedValue said{"behavior://project/game-screen", "screen", "saga.say", "", "String",
                                       SagaEditor::kValuesPanelSaying};
    ASSERT_EQ(SagaEditor::WatchValue(project.root, said, kPanel), "");
    ASSERT_EQ(SagaEditor::WatchValue(project.root, said, kPanel), "") << "the same twice changes nothing";
    const SagaEditor::WatchedValue coins{"behavior://project/game-screen", "screen", "coins", "Coins", "Int32"};
    ASSERT_EQ(SagaEditor::WatchValue(project.root, coins, kPanel), "");
    const auto config = ReadJson(project.root / "Content/UI/runtime.ui.json");
    ASSERT_EQ(config["textBindings"].size(), 2u);
    EXPECT_EQ(config["textBindings"][0]["elementId"], "saga-say");
    EXPECT_EQ(config["textBindings"][0]["format"], "{value}") << "no label before the words";
    EXPECT_EQ(config["textBindings"][0]["valueType"], "String");
    EXPECT_EQ(config["textBindings"][1]["elementId"], "saga-value-1") << "the first line stays free for numbers";
    EXPECT_EQ(config["textBindings"][1]["format"], "Coins: {value}");

    // Another value cannot take the element something already shows in.
    const SagaEditor::WatchedValue other{"behavior://project/door", "door", "note", "", "String",
                                         SagaEditor::kValuesPanelSaying};
    EXPECT_NE(SagaEditor::WatchValue(project.root, other, kPanel), "");
}

TEST(ValuesPanelTests, TheUiPackageScreenGetsItsDocumentsAndAButtonPerControl)
{
    Project project;
    const SagaEditor::UiScreenRequest request{"behavior://project/game-screen", "screen", {"Jump", "Use"}};
    std::vector<std::string> slots;
    ASSERT_EQ(SagaEditor::ShowUiScreen(project.root, request, &slots), "");
    EXPECT_EQ(slots, (std::vector<std::string>{"Jump", "Use"}));
    const auto config = ReadJson(project.root / "Content/UI/runtime.ui.json");
    std::vector<std::string> documents;
    for (const auto& document : config["documents"]) documents.push_back(document["documentId"].get<std::string>());
    EXPECT_EQ(documents, (std::vector<std::string>{"saga.ui", "saga.ui.menu", "saga.ui.talk", "saga.ui.bar-1",
                                                   "saga.ui.bar-2", "saga.ui.bar-3", "saga.ui.button-1",
                                                   "saga.ui.button-2"}));
    EXPECT_EQ(config["documents"][0]["path"], "@saga/ui.rml");
    EXPECT_EQ(config["documents"][0]["visibility"]["stateKey"], SagaEditor::kUiShownKey);
    EXPECT_EQ(config["documents"][6]["visibility"]["stateKey"], "saga.ui.button-1");
    EXPECT_EQ(config["stylesheets"][0]["path"], "@saga/ui.rcss");
    // Six styled pieces in six colors and three sizes, the countdown, the
    // menu's title, the talk's name and words, and each bar's name.
    EXPECT_EQ(config["textBindings"].size(), 108u + 1u + 1u + 2u + 3u);
    EXPECT_EQ(config["progressBindings"].size(), 18u) << "three bars with a fill per color";
    ASSERT_EQ(config["inputLabelBindings"].size(), 2u);
    EXPECT_EQ(config["inputLabelBindings"][1]["actionId"], "Use");
    EXPECT_EQ(config["inputLabelBindings"][1]["documentId"], "saga.ui.button-2");
    EXPECT_EQ(config["inputLabelBindings"][1]["activateOnClick"], true);

    // The same controls again change nothing; a fifth button has no room.
    const SagaEditor::UiScreenRequest more{"behavior://project/game-screen", "screen",
                                           {"Jump", "Restart", "Pause", "Quit"}};
    slots.clear();
    EXPECT_NE(SagaEditor::ShowUiScreen(project.root, more, &slots).find("Quit"), std::string::npos);
    EXPECT_EQ(slots, (std::vector<std::string>{"Jump", "Use", "Restart", "Pause"}));
    const auto again = ReadJson(project.root / "Content/UI/runtime.ui.json");
    EXPECT_EQ(again["documents"].size(), 10u);
    EXPECT_EQ(again["inputLabelBindings"].size(), 4u);
    EXPECT_EQ(again["textBindings"].size(), 115u);
}

TEST(ValuesPanelTests, TheUiPackageDrawsBarsWithTheFontWhenTheProjectsBarsReadAnotherObject)
{
    Project project;
    WriteText(project.root / "MyGame.sagaproj",
              R"({"displayName": "MyGame", "uiDocuments": [{"id": "my-game.ui", "kind": "ui-config", "path": "Content/UI/runtime.ui.json"}]})");
    WriteText(project.root / "Content/UI/runtime.ui.json", R"({
        "documents": [], "fonts": [], "inputLabelBindings": [], "schemaVersion": 2, "screenId": "my-game.ui",
        "stylesheets": [], "textBindings": [],
        "progressBindings": [{"behaviorId": "behavior://project/rules", "documentId": "hud", "elementId": "energy",
                              "entityId": "game", "stateKey": "energy"}]})");
    ASSERT_EQ(SagaEditor::ShowUiScreen(project.root, {"behavior://project/game-screen", "screen", {}}), "");
    const auto config = ReadJson(project.root / "Content/UI/runtime.ui.json");
    EXPECT_EQ(config["progressBindings"].size(), 1u) << "the project's own bar stays, and the package adds none";
    for (const auto& document : config["documents"])
        EXPECT_NE(document["documentId"].get<std::string>().rfind("saga.ui.bar-", 0), 0u);
    EXPECT_EQ(config["textBindings"].size(), 108u + 1u + 1u + 2u + 3u) << "three bars drawn with the font";
}
