// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/Kit/KitLibrary.h"
#include "SagaEditor/Kit/SagaAssets.h"
#include "SagaEditor/Kit/Toolbox.h"
#include "SagaEditor/SceneEditing/GameplayPieces.h"
#include "SagaEditor/SceneEditing/SceneDocument.h"
#include "SagaEditor/SceneEditing/SceneDocumentTransaction.h"
#include "SagaEditor/Scripting/NewBehavior.h"
#include "TestSourceRoot.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>

namespace
{
using Json = nlohmann::json;

std::vector<std::string> BehaviorsOf(const SagaEditor::KitItem& item)
{
    std::vector<std::string> behaviors;
    for (const auto& object : item.objects)
        for (const auto& component : Json::parse(object.componentsJson))
            if (component.value("type", std::string{}) == "BehaviorAttachment")
                behaviors.push_back(component.value("behaviorModuleId", std::string{}));
    return behaviors;
}

std::filesystem::path EmptyScene(const char* name)
{
    const auto path = std::filesystem::temp_directory_path() /
        (std::string(name) + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".json");
    std::ofstream(path) << R"({"schemaVersion":1,"sceneId":"main","entities":[]})";
    return path;
}

std::string TreeOf(const SagaEditor::KitItem& item)
{
    Json tree = Json::array();
    for (const auto& object : item.objects)
    {
        Json entry{{"name", object.name}, {"components", Json::parse(object.componentsJson)}};
        if (object.parent) entry["parent"] = *object.parent;
        if (!object.kind.empty()) entry["kind"] = object.kind;
        if (!object.place.empty()) entry["place"] = object.place;
        tree.push_back(std::move(entry));
    }
    return tree.dump();
}
} // namespace

TEST(KitLibraryTests, EveryPartRunsTheBehaviorItBringsAndKeepsItsOwnPlace)
{
    std::set<std::string> keys;
    std::set<std::string> classes;
    const auto& categories = SagaEditor::ToolboxCategories();
    ASSERT_GE(SagaEditor::KitLibraryParts().size(), 35u);
    for (const auto& part : SagaEditor::KitLibraryParts())
    {
        EXPECT_TRUE(keys.insert(part.key).second) << part.key;
        EXPECT_EQ(part.key.rfind("saga/", 0), 0u) << part.key;
        EXPECT_FALSE(part.description.empty()) << part.key;
        EXPECT_FALSE(part.tagline.empty()) << part.key;
        ASSERT_EQ(part.objects.size(), 1u) << part.key;
        // Its shelf is one the Library shows.
        const auto category = std::find_if(categories.begin(), categories.end(),
            [&part](const auto& known) { return known.id == part.category; });
        ASSERT_NE(category, categories.end()) << part.key;
        EXPECT_TRUE(std::any_of(category->subcategories.begin(), category->subcategories.end(),
            [&part](const auto& group) { return group.id == part.subcategory; })) << part.key;

        const auto behaviors = BehaviorsOf(part);
        if (part.scripts.empty())
        {
            EXPECT_TRUE(behaviors.empty()) << part.key;
            continue;
        }
        ASSERT_EQ(part.scripts.size(), 1u) << part.key;
        ASSERT_EQ(behaviors.size(), 1u) << part.key;
        const auto declared = SagaEditor::BehaviorIdsDeclaredIn(part.scripts.front().source);
        ASSERT_EQ(declared.size(), 1u) << part.key;
        EXPECT_EQ(declared.front(), behaviors.front()) << part.key;
        EXPECT_EQ(SagaEditor::BehaviorIdFromClassName(
            std::filesystem::path(part.scripts.front().fileName).stem().string()), declared.front()) << part.key;
        EXPECT_TRUE(classes.insert(part.scripts.front().fileName).second) << "two parts write one file";
        // Nothing a creator didn't write runs: plain high-level C#, no package.
        EXPECT_NE(part.scripts.front().source.find("SagaBehavior"), std::string::npos) << part.key;
        EXPECT_EQ(part.scripts.front().source.find("namespace "), std::string::npos) << part.key;
    }
    // The Add menu's pieces keep their own files.
    for (const auto& piece : SagaEditor::BuiltinGameplayPieces())
        EXPECT_FALSE(classes.contains(piece.scriptFileName)) << piece.id;
}

TEST(KitLibraryTests, EveryLookIsASagaAssetsModel)
{
    const auto catalog = SagaEditor::LoadSagaAssetCatalog(
        std::filesystem::path(SAGA_SOURCE_ROOT) / "Engine" / "Content" / "Editor" / "SagaAssets");
    ASSERT_TRUE(catalog.has_value());
    auto parts = SagaEditor::KitLibraryParts();
    parts.insert(parts.end(), SagaEditor::KitTemplates().begin(), SagaEditor::KitTemplates().end());
    for (const auto& part : parts)
    {
        if (part.look.empty()) continue;
        const auto* item = catalog->Find(part.look);
        ASSERT_NE(item, nullptr) << part.key << " wears " << part.look;
        EXPECT_FALSE(item->models.empty()) << part.look;
    }
}

TEST(KitLibraryTests, EveryTemplateIsOneObjectHoldingAWholeGame)
{
    ASSERT_EQ(SagaEditor::KitTemplates().size(), 7u);
    for (const auto& game : SagaEditor::KitTemplates())
    {
        EXPECT_EQ(game.category, "templates");
        ASSERT_GT(game.objects.size(), 8u) << game.key;
        EXPECT_FALSE(game.objects.front().parent) << game.key;
        // Every object is the template's, but a player's character: that goes in the Player Template.
        bool everyPlayer = false;
        for (std::size_t index = 1; index < game.objects.size(); ++index)
        {
            const auto& object = game.objects[index];
            if (object.place == "PlayerTemplate")
            {
                everyPlayer = true;
                EXPECT_FALSE(object.parent) << game.key << " " << object.name;
                continue;
            }
            EXPECT_EQ(object.parent, std::size_t{0}) << game.key << " " << object.name;
        }

        // Each behavior's C# comes along, once.
        std::set<std::string> files;
        for (const auto& script : game.scripts) EXPECT_TRUE(files.insert(script.fileName).second) << script.fileName;
        for (const auto& behavior : BehaviorsOf(game))
            EXPECT_TRUE(std::any_of(game.scripts.begin(), game.scripts.end(), [&behavior](const auto& script)
                { return SagaEditor::BehaviorIdsDeclaredIn(script.source) == std::vector<std::string>{behavior}; }))
                << game.key << " runs " << behavior;

        // Added to a scene, its player is the one every part looks for.
        const auto path = EmptyScene("saga-kit-template-");
        SagaEditor::SceneDocument scene(path);
        ASSERT_TRUE(scene.Load());
        SagaEditor::UndoRedoStack journal;
        SagaEditor::SceneDocumentTransaction edit(scene, journal);
        const auto root = edit.CreateEntityTree(std::nullopt, TreeOf(game));
        if (!root)
            for (const auto& object : game.objects)
                if (!edit.CreateEntity(object.name, std::nullopt, object.componentsJson))
                    ADD_FAILURE() << game.key << ": " << object.name << " " << object.componentsJson;
        ASSERT_TRUE(root.has_value()) << game.key;
        EXPECT_EQ(scene.Entities().size(), game.objects.size());
        if (everyPlayer)
        {
            // Each player races their own: there is no one "player" to look for.
            EXPECT_EQ(scene.FindEntity("player"), nullptr) << game.key;
            EXPECT_NE(scene.FindEntity("racer"), nullptr) << game.key;
            EXPECT_NE(scene.FindEntity("finish"), nullptr) << game.key;
        }
        else
        {
            const auto* player = scene.FindEntity("player");
            ASSERT_NE(player, nullptr) << game.key;
            EXPECT_EQ(player->parentEntityId, *root);
        }
        EXPECT_TRUE(scene.CanUndo());
        // Its solid ground keeps its colliders, though the scene was made before them.
        EXPECT_TRUE(std::any_of(scene.Entities().begin(), scene.Entities().end(), [](const auto& entity)
            { return std::any_of(entity.components.begin(), entity.components.end(),
                  [](const auto& component) { return component.type == "Collider"; }); })) << game.key;
        std::filesystem::remove(path);
    }
}

TEST(KitLibraryTests, PartsBringTheControlsTheyRead)
{
    const std::string empty = R"({"actions":[{"actionId":"Exit","bindings":[{"device":"Keyboard","control":"Escape"}]}]})";
    std::vector<std::string> added;
    const auto map = SagaEditor::InputMapWithActions(empty, {"Move", "Jump", "Look", "Restart", "Fly"}, &added);
    ASSERT_TRUE(map.has_value());
    EXPECT_EQ(added, (std::vector<std::string>{"Move", "Jump", "Look", "Restart"}));
    const auto json = Json::parse(*map);
    std::set<std::string> ids;
    for (const auto& action : json["actions"]) ids.insert(action["actionId"].get<std::string>());
    EXPECT_TRUE(ids.contains("Jump") && ids.contains("Look") && ids.contains("Restart"));
    for (const auto& action : json["actions"])
        if (action["actionId"] == "Jump")
            EXPECT_EQ(action["bindings"][0]["control"], "Space");
    // A second time nothing is missing, and a key already taken stays with its action.
    EXPECT_FALSE(SagaEditor::InputMapWithActions(*map, {"Move", "Jump"}).has_value());
    const std::string spaceTaken =
        R"({"actions":[{"actionId":"Fire","bindings":[{"device":"Keyboard","control":"Space"}]}]})";
    const auto jump = SagaEditor::InputMapWithActions(spaceTaken, {"Jump"});
    ASSERT_TRUE(jump.has_value());
    const auto withJump = Json::parse(*jump); // The loop only borrows it.
    for (const auto& action : withJump.at("actions"))
        if (action["actionId"] == "Jump")
            for (const auto& binding : action["bindings"]) EXPECT_NE(binding["control"], "Space");

    // A control the map has as another kind, or with every key taken, is
    // said when the part is added, instead of reading as nothing in Play.
    std::vector<std::string> problems;
    const std::string moveAsButton =
        R"({"actions":[{"actionId":"Move","bindings":[{"device":"Keyboard","control":"M"}]}]})";
    EXPECT_FALSE(SagaEditor::InputMapWithActions(moveAsButton, {"Move"}, nullptr, &problems).has_value());
    ASSERT_EQ(problems.size(), 1u);
    EXPECT_NE(problems[0].find("\"Move\" as a button"), std::string::npos) << problems[0];
    EXPECT_NE(problems[0].find("reads as zero"), std::string::npos) << problems[0];
    problems.clear();
    const std::string restartKeysTaken = R"({"actions":[)"
        R"({"actionId":"Reload","bindings":[{"device":"Keyboard","control":"R"}]},)"
        R"({"actionId":"Map","bindings":[{"device":"Gamepad","control":"Select"}]}]})";
    EXPECT_FALSE(SagaEditor::InputMapWithActions(restartKeysTaken, {"Restart"}, nullptr, &problems).has_value());
    ASSERT_EQ(problems.size(), 1u);
    EXPECT_NE(problems[0].find("Give \"Restart\" a free key"), std::string::npos) << problems[0];
    problems.clear();
    EXPECT_FALSE(SagaEditor::InputMapWithActions(*map, {"Move", "Jump"}, nullptr, &problems).has_value());
    EXPECT_TRUE(problems.empty()) << "controls of the right kind say nothing";

    const SagaEditor::KitItem* jumper = nullptr;
    for (const auto& part : SagaEditor::KitLibraryParts())
        if (part.key == "saga/jumping-player") jumper = &part;
    ASSERT_NE(jumper, nullptr);
    EXPECT_TRUE(jumper->steeredWithMove);
    EXPECT_EQ(jumper->controls, std::vector<std::string>{"Jump"});
}

TEST(KitLibraryTests, TheLibraryShelvesTheNewPartsAndOffersTemplatesFirst)
{
    const auto entries = SagaEditor::BuildToolboxEntries(SagaEditor::SagaKitItems(), nullptr);
    const auto find = [&entries](const std::string& key)
    {
        return std::find_if(entries.begin(), entries.end(), [&key](const auto& entry) { return entry.key == key; });
    };
    ASSERT_NE(find("saga/spike-trap"), entries.end());
    EXPECT_EQ(find("saga/spike-trap")->subcategory, "hazards");
    EXPECT_EQ(find("saga/baseplate")->category, "basics");
    EXPECT_EQ(find("saga/day-night-sun")->category, "effects");
    EXPECT_EQ(find("saga/template-obby")->category, "templates");
    EXPECT_FALSE(find("saga/template-obby")->fits2D);
    EXPECT_TRUE(find("saga/template-platformer-2d")->fits2D);
    // A 2D player for sprites, and a door that leads to another scene, 2D or 3D.
    ASSERT_NE(find("saga/platformer-2d-player"), entries.end());
    EXPECT_EQ(find("saga/platformer-2d-player")->subcategory, "players");
    EXPECT_TRUE(find("saga/platformer-2d-player")->fits2D);
    EXPECT_FALSE(find("saga/platformer-2d-player")->fits3D);
    ASSERT_NE(find("saga/scene-door"), entries.end());
    EXPECT_EQ(find("saga/scene-door")->subcategory, "doors");
    EXPECT_TRUE(find("saga/scene-door")->fits2D);
    EXPECT_TRUE(find("saga/scene-door")->fits3D);
    // A player seen from above walks every way, and nothing falls around it.
    ASSERT_NE(find("saga/top-down-2d-player"), entries.end());
    EXPECT_EQ(find("saga/top-down-2d-player")->subcategory, "players");
    EXPECT_TRUE(find("saga/top-down-2d-player")->fits2D);
    EXPECT_FALSE(find("saga/top-down-2d-player")->fits3D);

    SagaEditor::ToolboxQuery query;
    query.text = "trampoline";
    const auto found = SagaEditor::SearchToolbox(entries, query);
    ASSERT_FALSE(found.empty());
    query.text = "obby";
    bool template_found = false;
    for (const auto& shelf : SagaEditor::SearchToolbox(entries, query))
        for (const auto* entry : shelf.entries) template_found = template_found || entry->key == "saga/template-obby";
    EXPECT_TRUE(template_found);

    const auto home = SagaEditor::ToolboxHome(entries, nullptr, std::nullopt);
    ASSERT_FALSE(home.empty());
    EXPECT_EQ(home.front().id, "templates");
    EXPECT_EQ(home.front().entries.size(), 7u);
}

TEST(KitLibraryTests, SuggestionsOfferWhatWorksWithTheLastPartAndWhatTheSceneLacks)
{
    const auto entries = SagaEditor::BuildToolboxEntries(SagaEditor::SagaKitItems(), nullptr);
    const auto keys = [](const std::vector<SagaEditor::ToolboxSuggestion>& suggestions)
    {
        std::vector<std::string> found;
        for (const auto& suggestion : suggestions)
        {
            EXPECT_FALSE(suggestion.reason.empty()) << suggestion.entry->key;
            found.push_back(suggestion.entry->key);
        }
        return found;
    };
    const auto contains = [](const std::vector<std::string>& list, const char* key)
    { return std::find(list.begin(), list.end(), key) != list.end(); };

    EXPECT_TRUE(contains(keys(SagaEditor::ToolboxSuggestions(entries, {"saga/coop-door"}, "saga/coop-door")),
                         "saga/coop-plate"));
    EXPECT_TRUE(contains(keys(SagaEditor::ToolboxSuggestions(entries, {"saga/coop-plate"}, "saga/coop-plate")),
                         "saga/coop-door"));

    // A Locked Door just added: its Key first.
    auto found = keys(SagaEditor::ToolboxSuggestions(entries, {"saga/locked-door"}, "saga/locked-door"));
    ASSERT_FALSE(found.empty());
    EXPECT_EQ(found.front(), "saga/key");
    EXPECT_TRUE(contains(found, "saga/player")) << "the door opens for the player";

    // Lava and a jumping player: a checkpoint and solid ground, nothing already there.
    found = keys(SagaEditor::ToolboxSuggestions(entries, {"saga/lava", "saga/jumping-player", "saga/goal"}, {}));
    EXPECT_TRUE(contains(found, "saga/checkpoint"));
    EXPECT_TRUE(contains(found, "saga/baseplate"));
    EXPECT_FALSE(contains(found, "saga/player")) << "the scene has a player";
    EXPECT_FALSE(contains(found, "saga/goal")) << "already used";

    // An empty scene, or one with only scenery, needs no advice.
    EXPECT_TRUE(SagaEditor::ToolboxSuggestions(entries, {}, {}).empty());
    EXPECT_TRUE(SagaEditor::ToolboxSuggestions(entries, {"saga/object.cube"}, {}).empty());
    EXPECT_LE(SagaEditor::ToolboxSuggestions(entries, {"saga/coin", "saga/lava", "saga/chaser"}, "saga/coin", {}, 3).size(), 3u);
}

TEST(KitLibraryTests, RaceForTwoGivesEveryPlayerTheirOwnRacer)
{
    const auto& templates = SagaEditor::KitTemplates();
    const auto race = std::find_if(templates.begin(), templates.end(),
        [](const auto& item) { return item.key == "saga/template-race-for-two"; });
    ASSERT_NE(race, templates.end());
    const auto path = std::filesystem::temp_directory_path() /
        ("saga-kit-race-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".json");
    std::ofstream(path) << R"({"schemaVersion":3,"sceneId":"main","dimension":"3D","entities":[]})";
    SagaEditor::SceneDocument scene(path);
    ASSERT_TRUE(scene.Load());
    SagaEditor::UndoRedoStack journal;
    SagaEditor::SceneDocumentTransaction edit(scene, journal);
    ASSERT_TRUE(edit.CreateEntityTree(std::nullopt, TreeOf(*race)).has_value());
    const auto* racer = scene.FindEntity("racer");
    ASSERT_NE(racer, nullptr);
    EXPECT_EQ(racer->place, "PlayerTemplate") << "each player who joins gets a copy";
    EXPECT_EQ(racer->kind, "Character");
    EXPECT_FALSE(racer->parentEntityId);
    int starts = 0;
    for (const auto& entity : scene.Entities())
        if (entity.kind == "PlayerStart")
        {
            ++starts;
            EXPECT_EQ(entity.place, "World");
        }
    EXPECT_EQ(starts, 2);
    const auto* finish = scene.FindEntity("finish");
    ASSERT_NE(finish, nullptr) << "the racers look for the finish by its id";
    EXPECT_EQ(finish->place, "World");
    EXPECT_NE(scene.FindEntity("game"), nullptr) << "the Game object keeps the rules every player shares";
    std::filesystem::remove(path);
}
