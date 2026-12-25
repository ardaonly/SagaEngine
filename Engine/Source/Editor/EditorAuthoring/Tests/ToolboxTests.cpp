// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Kit/Toolbox.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>

namespace
{
namespace fs = std::filesystem;
using namespace SagaEditor;

fs::path TempFolder(const char* tag)
{
    const auto path = fs::temp_directory_path() / (std::string("saga-toolbox-") + tag + "-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(path);
    return path;
}

KitItem Part(const std::string& key, const std::string& name, bool behavior)
{
    KitItem item;
    item.key = key;
    item.displayName = name;
    item.tagline = "Does a thing";
    item.objects.push_back({name, "[]", std::nullopt});
    if (behavior) item.scripts.push_back({name + ".cs", "class X {}"});
    return item;
}

SagaAssetCatalog Catalog()
{
    SagaAssetCatalog catalog;
    catalog.sources = {{"kaykit", "KayKit", "CC0-1.0", "KayKit by Kay Lousberg", ""}};
    catalog.categories = {{"characters", "Characters"}, {"props", "Props"}, {"pickups", "Pickups"},
                          {"backgrounds", "Backgrounds"}};
    catalog.collections = {{"lighthouse-bay", "Lighthouse Bay"}, {"saga-city", "Saga City"}};
    SagaAssetItem pearl;
    pearl.id = "saga.pearl";
    pearl.title = "Pearl";
    pearl.category = "characters";
    pearl.collection = "lighthouse-bay";
    pearl.keywords = {"rabbit", "beach"};
    pearl.costumes.push_back({});
    pearl.models.push_back({});
    SagaAssetItem barrel;
    barrel.id = "kaykit.Barrel_A";
    barrel.title = "Barrel";
    barrel.category = "props";
    barrel.collection = "saga-city";
    barrel.source = "kaykit";
    barrel.models.push_back({});
    SagaAssetItem star;
    star.id = "saga.star";
    star.title = "Shiny star";
    star.category = "pickups";
    star.collection = "saga-city";
    star.models.push_back({});
    star.costumes.push_back({});
    SagaAssetItem hills;
    hills.id = "kenney.background_color_hills";
    hills.title = "Hills";
    hills.category = "backgrounds";
    hills.costumes.push_back({});
    catalog.items = {pearl, barrel, star, hills};
    return catalog;
}

std::vector<ToolboxEntry> Library()
{
    const std::vector<KitItem> parts{Part("saga/player", "Player", true), Part("saga/coin", "Coin", true),
                                     Part("saga/lava", "Lava", true), Part("saga/object.cube", "Cube", false),
                                     Part("saga/object.light", "Light", false)};
    const auto catalog = Catalog();
    return BuildToolboxEntries(parts, &catalog, {Part("mine/Red Door", "Red Door", true)});
}

std::vector<std::string> Titles(const ToolboxShelf& shelf)
{
    std::vector<std::string> titles;
    for (const auto* entry : shelf.entries) titles.push_back(entry->title);
    return titles;
}

std::vector<std::string> Ids(const std::vector<ToolboxShelf>& shelves)
{
    std::vector<std::string> ids;
    for (const auto& shelf : shelves) ids.push_back(shelf.id);
    return ids;
}
} // namespace

TEST(ToolboxTests, EveryPartAndAssetHasACategoryAndWhatItFits)
{
    const auto entries = Library();
    ASSERT_EQ(entries.size(), 10u);
    for (const auto& entry : entries)
    {
        EXPECT_NE(FindToolboxCategory(entry.category), nullptr) << entry.key;
        if (!entry.subcategory.empty())
        {
            const auto& subs = FindToolboxCategory(entry.category)->subcategories;
            EXPECT_TRUE(std::any_of(subs.begin(), subs.end(), [&](const ToolboxGroup& group)
                { return group.id == entry.subcategory; })) << entry.key << " " << entry.subcategory;
        }
    }
    const auto* coin = FindToolboxEntry(entries, "saga/coin");
    ASSERT_TRUE(coin);
    EXPECT_EQ(coin->kind, ToolboxKind::Piece);
    EXPECT_EQ(coin->category, "gameplay");
    EXPECT_EQ(coin->subcategory, "pickups");
    EXPECT_TRUE(coin->hasBehavior);
    const auto* cube = FindToolboxEntry(entries, "saga/object.cube");
    ASSERT_TRUE(cube);
    EXPECT_EQ(cube->kind, ToolboxKind::Object);
    EXPECT_EQ(cube->category, "basics");
    const auto* pearl = FindToolboxEntry(entries, "asset/saga.pearl");
    ASSERT_TRUE(pearl);
    EXPECT_EQ(pearl->kind, ToolboxKind::Model);
    EXPECT_EQ(pearl->category, "characters");
    EXPECT_EQ(pearl->themeTitle, "Lighthouse Bay");
    EXPECT_TRUE(pearl->fits2D && pearl->fits3D);
    const auto* star = FindToolboxEntry(entries, "asset/saga.star");
    ASSERT_TRUE(star);
    EXPECT_EQ(star->category, "models");
    EXPECT_EQ(star->subcategory, "collectibles");
    const auto* barrel = FindToolboxEntry(entries, "asset/kaykit.Barrel_A");
    ASSERT_TRUE(barrel);
    EXPECT_EQ(barrel->source, "KayKit");
    EXPECT_FALSE(barrel->fits2D) << "a model without 2D looks has nothing to show in a 2D scene";
    const auto* hills = FindToolboxEntry(entries, "asset/kenney.background_color_hills");
    ASSERT_TRUE(hills);
    EXPECT_EQ(hills->kind, ToolboxKind::Picture);
    EXPECT_EQ(hills->category, "images");
    EXPECT_FALSE(hills->fits3D);
    const auto* mine = FindToolboxEntry(entries, "mine/Red Door");
    ASSERT_TRUE(mine);
    EXPECT_EQ(mine->kind, ToolboxKind::Saved);
    EXPECT_EQ(mine->category, "my-kit");
}

TEST(ToolboxTests, SearchFindsWordsInNamesKeywordsAndCategoriesAcrossEveryKind)
{
    const auto entries = Library();
    const auto byWord = [&](const char* text)
    {
        ToolboxQuery query;
        query.text = text;
        std::vector<std::string> keys;
        for (const auto& shelf : SearchToolbox(entries, query))
            for (const auto* entry : shelf.entries) keys.push_back(entry->key);
        return keys;
    };
    EXPECT_EQ(byWord("RABBIT"), std::vector<std::string>{"asset/saga.pearl"});
    EXPECT_EQ(byWord("coins"), std::vector<std::string>{"saga/coin"}) << "a plural finds the part";
    EXPECT_EQ(byWord("kill brick"), std::vector<std::string>{"saga/lava"}) << "every word must match";
    EXPECT_EQ(byWord("kaykit"), std::vector<std::string>{"asset/kaykit.Barrel_A"}) << "who made it";
    EXPECT_EQ(byWord("hazards"), std::vector<std::string>{"saga/lava"}) << "its subcategory";
    EXPECT_EQ(byWord("collectibles"), (std::vector<std::string>{"saga/coin", "asset/saga.star"}));
    EXPECT_TRUE(byWord("red door").empty()) << "My Kit keeps its own tab";
    EXPECT_TRUE(byWord("nothing like this").empty());
}

TEST(ToolboxTests, ResultsComeInOneShelfForEachCategoryOrSubcategory)
{
    const auto entries = Library();
    ToolboxQuery all;
    EXPECT_EQ(Ids(SearchToolbox(entries, all)),
              (std::vector<std::string>{"gameplay", "basics", "models", "characters", "images"}));

    ToolboxQuery gameplay;
    gameplay.category = "gameplay";
    const auto shelves = SearchToolbox(entries, gameplay);
    EXPECT_EQ(Ids(shelves), (std::vector<std::string>{"players", "pickups", "hazards"}));
    EXPECT_EQ(shelves[2].title, "Hazards and enemies");

    ToolboxQuery pickups = gameplay;
    pickups.subcategory = "pickups";
    const auto one = SearchToolbox(entries, pickups);
    ASSERT_EQ(one.size(), 1u);
    EXPECT_EQ(Titles(one[0]), std::vector<std::string>{"Coin"});

    ToolboxQuery mine;
    mine.category = "my-kit";
    ASSERT_EQ(SearchToolbox(entries, mine).size(), 1u);
    EXPECT_EQ(Titles(SearchToolbox(entries, mine)[0]), std::vector<std::string>{"Red Door"});
}

TEST(ToolboxTests, FiltersKeepBehaviorsTheSceneKindAndATheme)
{
    const auto entries = Library();
    const auto keys = [&](const ToolboxQuery& query)
    {
        std::vector<std::string> found;
        for (const auto& shelf : SearchToolbox(entries, query))
            for (const auto* entry : shelf.entries) found.push_back(entry->key);
        return found;
    };
    ToolboxQuery behaviors;
    behaviors.behaviorOnly = true;
    EXPECT_EQ(keys(behaviors), (std::vector<std::string>{"saga/player", "saga/coin", "saga/lava"}));

    ToolboxQuery twoD;
    twoD.category = "models";
    twoD.fitsTwoDimensional = true;
    EXPECT_EQ(keys(twoD), std::vector<std::string>{"asset/saga.star"});
    twoD.category = "images";
    EXPECT_EQ(keys(twoD), std::vector<std::string>{"asset/kenney.background_color_hills"});
    twoD.fitsTwoDimensional = false;
    EXPECT_TRUE(keys(twoD).empty()) << "a backdrop picture has nothing to show in a 3D scene";

    ToolboxQuery city;
    city.theme = "saga-city";
    EXPECT_EQ(keys(city), (std::vector<std::string>{"asset/kaykit.Barrel_A", "asset/saga.star"}));
    const auto themes = ToolboxThemes(entries);
    ASSERT_EQ(themes.size(), 2u);
    EXPECT_EQ(themes[0].title, "Lighthouse Bay");
}

TEST(ToolboxTests, SortingByNameAndByRecentUse)
{
    const auto entries = Library();
    ToolboxHistory history(TempFolder("sort"));
    history.Use("saga/object.cube");
    history.Use("saga/lava");
    ToolboxQuery query;
    query.category = "basics";
    query.sort = ToolboxSort::Name;
    auto shelves = SearchToolbox(entries, query, &history);
    ASSERT_EQ(Ids(shelves), (std::vector<std::string>{"shapes", "lights"}));

    ToolboxQuery everything;
    everything.sort = ToolboxSort::RecentlyUsed;
    shelves = SearchToolbox(entries, everything, &history);
    ASSERT_FALSE(shelves.empty());
    EXPECT_EQ(shelves[0].entries.front()->key, "saga/lava") << "used last comes first";
    EXPECT_EQ(shelves[1].entries.front()->key, "saga/object.cube");

    everything.sort = ToolboxSort::Name;
    shelves = SearchToolbox(entries, everything, &history);
    EXPECT_EQ(Titles(shelves[0]), (std::vector<std::string>{"Coin", "Lava", "Player"}));
}

TEST(ToolboxTests, HistoryKeepsFavoritesAndRecentAcrossSessions)
{
    const auto folder = TempFolder("history");
    {
        ToolboxHistory history(folder);
        history.Load();
        EXPECT_TRUE(history.Recent().empty());
        for (int index = 0; index < 30; ++index) history.Use("saga/part" + std::to_string(index));
        history.Use("saga/coin");
        history.Use("saga/part29");
        EXPECT_TRUE(history.ToggleFavorite("asset/saga.pearl"));
        EXPECT_TRUE(history.ToggleFavorite("saga/coin"));
        EXPECT_TRUE(history.ToggleFavorite("saga/lava"));
        EXPECT_FALSE(history.ToggleFavorite("saga/lava"));
    }
    ToolboxHistory again(folder);
    again.Load();
    ASSERT_EQ(again.Recent().size(), ToolboxHistory::kRecentLimit);
    EXPECT_EQ(again.Recent()[0], "saga/part29") << "using it again moves it to the front";
    EXPECT_EQ(again.Recent()[1], "saga/coin");
    EXPECT_EQ(std::count(again.Recent().begin(), again.Recent().end(), "saga/part29"), 1);
    EXPECT_EQ(again.RecentRank("saga/coin"), 1u);
    EXPECT_FALSE(again.RecentRank("saga/part0").has_value()) << "the oldest fall off";
    EXPECT_EQ(again.Favorites(), (std::vector<std::string>{"asset/saga.pearl", "saga/coin"}));
    EXPECT_TRUE(again.IsFavorite("saga/coin"));
    again.Forget("saga/coin");
    EXPECT_FALSE(again.IsFavorite("saga/coin"));
    EXPECT_FALSE(again.RecentRank("saga/coin").has_value());

    std::ofstream(folder / "history.json") << "{ broken";
    ToolboxHistory broken(folder);
    broken.Load();
    EXPECT_TRUE(broken.Recent().empty()) << "a broken file is an empty history";
}

TEST(ToolboxTests, TheFirstPageShowsFavoritesRecentAndShelvesForTheScene)
{
    const auto entries = Library();
    ToolboxHistory history(TempFolder("home"));
    history.ToggleFavorite("asset/kaykit.Barrel_A");
    history.Use("saga/coin");
    auto shelves = ToolboxHome(entries, &history);
    ASSERT_GE(shelves.size(), 4u);
    EXPECT_EQ(shelves[0].id, "favorites");
    EXPECT_EQ(Titles(shelves[0]), std::vector<std::string>{"Barrel"});
    EXPECT_EQ(shelves[1].id, "recent");
    EXPECT_EQ(Titles(shelves[1]), std::vector<std::string>{"Coin"});
    const auto ids = Ids(shelves);
    EXPECT_NE(std::find(ids.begin(), ids.end(), "start"), ids.end());
    EXPECT_NE(std::find(ids.begin(), ids.end(), "characters"), ids.end());

    // In a 2D scene the 3D-only barrel is left out, and its shelf with it.
    shelves = ToolboxHome(entries, &history, true);
    EXPECT_NE(shelves[0].id, "favorites");
    for (const auto& shelf : shelves)
        for (const auto* entry : shelf.entries) EXPECT_TRUE(entry->fits2D) << entry->key;

    const auto none = ToolboxHome(entries, nullptr);
    EXPECT_NE(none.front().id, "favorites");
}

TEST(ToolboxTests, EveryShippedPartAndAssetLandsInAKnownShelf)
{
    std::string problem;
    const auto catalog = LoadSagaAssetCatalog(
        fs::path(SAGA_SOURCE_ROOT) / "Engine" / "Content" / "Editor" / "SagaAssets", &problem);
    ASSERT_TRUE(catalog) << problem;
    const auto entries = BuildToolboxEntries(SagaKitItems(), &*catalog);
    ASSERT_EQ(entries.size(), SagaKitItems().size() + catalog->items.size());
    for (const auto& entry : entries)
    {
        const auto* category = FindToolboxCategory(entry.category);
        ASSERT_NE(category, nullptr) << entry.key;
        if (category->subcategories.empty()) continue;
        EXPECT_TRUE(std::any_of(category->subcategories.begin(), category->subcategories.end(),
            [&](const ToolboxGroup& group) { return group.id == entry.subcategory; }))
            << entry.key << " has no shelf in " << entry.category;
    }
    // Every hand-picked shelf of the first page finds what it names.
    for (const auto& shelf : ToolboxHome(entries, nullptr))
        EXPECT_GE(shelf.entries.size(), 5u) << shelf.id;
}
