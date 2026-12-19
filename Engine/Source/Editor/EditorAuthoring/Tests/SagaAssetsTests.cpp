// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Kit/SagaAssets.h"

#include <nlohmann/json.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace
{
namespace fs = std::filesystem;

fs::path ShippedAssets()
{
    return fs::path(SAGA_SOURCE_ROOT) / "Engine" / "Content" / "Editor" / "SagaAssets";
}

fs::path TempFolder(const char* tag)
{
    const auto path = fs::temp_directory_path() / (std::string("saga-assets-") + tag + "-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(path);
    return path;
}

bool Ascii(const std::string& text)
{
    return std::all_of(text.begin(), text.end(), [](unsigned char c) { return c < 0x80; });
}

nlohmann::json ReadJson(const fs::path& path)
{
    std::ifstream file(path);
    std::stringstream text;
    text << file.rdbuf();
    return nlohmann::json::parse(text.str());
}

/// A one-item catalog whose image is "abc" with the given hash.
fs::path TinyCatalog(const char* tag, const std::string& hash, const std::string& file = "Saga/one.png")
{
    const auto root = TempFolder(tag);
    fs::create_directories(root / "Saga");
    std::ofstream(root / "Saga" / "one.png", std::ios::binary) << "abc";
    nlohmann::json catalog = {
        {"schema", "saga-assets"}, {"schemaVersion", 1},
        {"sources", {{{"id", "saga"}, {"title", "Saga"}, {"license", "CC-BY-4.0"},
                      {"attribution", "Saga Assets by Arda Koyuncu, licensed under CC BY 4.0"}}}},
        {"categories", {{{"id", "props"}, {"title", "Props"}}}},
        {"items", {{{"id", "saga.one"}, {"title", "One"}, {"category", "props"}, {"source", "saga"},
                    {"costumes", {{{"id", "saga.one"}, {"name", "Default"}, {"file", file},
                                   {"width", 1}, {"height", 1}, {"sha256", hash}}}}}}},
    };
    std::ofstream(root / "catalog.json") << catalog.dump();
    return root;
}

// SHA-256 of "abc".
constexpr const char* kAbcHash = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
} // namespace

TEST(SagaAssetsTests, TheCatalogThatShipsListsEveryAssetInEnglishWithItsFiles)
{
    std::string problem;
    const auto catalog = SagaEditor::LoadSagaAssetCatalog(ShippedAssets(), &problem);
    ASSERT_TRUE(catalog) << problem;
    EXPECT_EQ(catalog->items.size(), 127u);
    for (const auto& item : catalog->items)
    {
        SCOPED_TRACE(item.id);
        EXPECT_TRUE(Ascii(item.id) && Ascii(item.title));
        for (const auto& word : item.keywords) EXPECT_TRUE(Ascii(word)) << word;
        EXPECT_NE(catalog->CategoryTitle(item.category), item.category);
        const auto* source = catalog->Source(item.source);
        ASSERT_NE(source, nullptr);
        EXPECT_FALSE(source->license.empty());
        EXPECT_FALSE(source->attribution.empty());
        for (const auto& costume : item.costumes)
        {
            EXPECT_TRUE(Ascii(costume.name)) << costume.name;
            EXPECT_TRUE(fs::is_regular_file(catalog->root / costume.file)) << costume.file;
        }
        for (const auto& model : item.models)
        {
            EXPECT_TRUE(fs::is_regular_file(catalog->root / model.file)) << model.file;
            EXPECT_TRUE(fs::is_regular_file(catalog->root / model.preview)) << model.preview;
        }
        for (const auto& clip : item.clips) EXPECT_TRUE(Ascii(clip.title)) << clip.title;
        EXPECT_TRUE(fs::is_regular_file(catalog->CardPicture(item)));
    }

    const auto* pearl = catalog->Find("saga.pearl");
    ASSERT_NE(pearl, nullptr);
    EXPECT_EQ(pearl->title, "Pearl");
    EXPECT_EQ(pearl->costumes.size(), 6u);
    EXPECT_EQ(pearl->models.size(), 1u);
    ASSERT_FALSE(pearl->clips.empty());
    EXPECT_EQ(pearl->clips.front().title, "Walk");
    EXPECT_EQ(catalog->Source("saga")->license, "CC-BY-4.0");
    EXPECT_EQ(catalog->Source("kenney")->license, "CC0-1.0");
    EXPECT_EQ(catalog->Source("kaykit")->license, "CC0-1.0");
}

TEST(SagaAssetsTests, SearchMatchesTitlesKeywordsAndCategories)
{
    const auto catalog = SagaEditor::LoadSagaAssetCatalog(ShippedAssets());
    ASSERT_TRUE(catalog);
    const auto cats = SagaEditor::SearchSagaAssets(*catalog, "Cat");
    EXPECT_TRUE(std::any_of(cats.begin(), cats.end(),
        [](const auto* item) { return item->id == "saga.sagox"; }));

    const auto vehicles = SagaEditor::SearchSagaAssets(*catalog, "", "vehicles");
    EXPECT_EQ(vehicles.size(), 4u);
    for (const auto* item : vehicles) EXPECT_EQ(item->category, "vehicles");

    EXPECT_TRUE(SagaEditor::SearchSagaAssets(*catalog, "yellow taxi").size() == 1u);
    EXPECT_TRUE(SagaEditor::SearchSagaAssets(*catalog, "no such thing here").empty());
}

TEST(SagaAssetsTests, CopyingAnAssetBringsOnlyTheChosenFilesAndItsCredit)
{
    const auto catalog = SagaEditor::LoadSagaAssetCatalog(ShippedAssets());
    ASSERT_TRUE(catalog);
    const auto* pearl = catalog->Find("saga.pearl");
    ASSERT_NE(pearl, nullptr);
    const auto project = TempFolder("project");
    EXPECT_FALSE(SagaEditor::ProjectHasSagaAsset(project, *pearl));

    const auto looks = SagaEditor::ImportSagaAsset(*catalog, *pearl, project, SagaEditor::SagaAssetParts::Costumes);
    ASSERT_TRUE(looks.failure.empty()) << looks.failure;
    EXPECT_EQ(looks.folder, fs::path("Content") / "SagaAssets" / "saga.pearl");
    EXPECT_EQ(looks.files.size(), 7u); // six costumes and asset.json
    EXPECT_FALSE(fs::exists(project / looks.folder / "saga.pearl.glb"));
    EXPECT_TRUE(fs::is_regular_file(project / looks.folder / "saga.pearl.blink.png"));
    EXPECT_EQ(looks.credit, "Saga Assets by Arda Koyuncu, licensed under CC BY 4.0");
    EXPECT_TRUE(SagaEditor::ProjectHasSagaAsset(project, *pearl));

    const auto record = ReadJson(project / looks.folder / "asset.json");
    EXPECT_EQ(record["title"], "Pearl");
    EXPECT_EQ(record["license"], "CC-BY-4.0");
    EXPECT_EQ(record["credit"], looks.credit);
    ASSERT_TRUE(record.contains("clips"));
    EXPECT_EQ(record["clips"][0]["title"], "Walk");
    EXPECT_EQ(record["clips"][0]["steps"][0][0], "saga.pearl.png");

    // Copying again with the model replaces the earlier copy.
    const auto all = SagaEditor::ImportSagaAsset(*catalog, *pearl, project);
    ASSERT_TRUE(all.failure.empty()) << all.failure;
    EXPECT_TRUE(fs::is_regular_file(project / all.folder / "saga.pearl.glb"));
    EXPECT_TRUE(fs::is_regular_file(project / all.folder / "saga.pearl.preview.png"));
    EXPECT_FALSE(fs::exists(project / "Content" / "SagaAssets" / "saga.pearl.copying"));
    fs::remove_all(project);
}

TEST(SagaAssetsTests, AFileThatDoesNotMatchItsHashCopiesNothing)
{
    const auto good = TinyCatalog("good", kAbcHash);
    const auto goodCatalog = SagaEditor::LoadSagaAssetCatalog(good);
    ASSERT_TRUE(goodCatalog);
    const auto project = TempFolder("damaged-project");
    EXPECT_TRUE(SagaEditor::ImportSagaAsset(*goodCatalog, goodCatalog->items.front(), project).failure.empty());

    const auto bad = TinyCatalog("bad", std::string(64, '0'));
    const auto badCatalog = SagaEditor::LoadSagaAssetCatalog(bad);
    ASSERT_TRUE(badCatalog);
    const auto other = TempFolder("damaged-other");
    const auto result = SagaEditor::ImportSagaAsset(*badCatalog, badCatalog->items.front(), other);
    EXPECT_NE(result.failure.find("damaged"), std::string::npos) << result.failure;
    EXPECT_FALSE(fs::exists(other / "Content"));

    const auto models = SagaEditor::ImportSagaAsset(*goodCatalog, goodCatalog->items.front(), other,
                                                    SagaEditor::SagaAssetParts::Models);
    EXPECT_EQ(models.failure, "One has no 3D model.");
    for (const auto& path : {good, bad, project, other}) fs::remove_all(path);
}

TEST(SagaAssetsTests, ACatalogThatPointsOutsideItsFolderIsRefused)
{
    const auto root = TinyCatalog("outside", kAbcHash, "../secret.png");
    std::string problem;
    EXPECT_FALSE(SagaEditor::LoadSagaAssetCatalog(root, &problem));
    EXPECT_NE(problem.find("outside the catalog folder"), std::string::npos) << problem;
    EXPECT_FALSE(SagaEditor::LoadSagaAssetCatalog(root / "missing", &problem));
    fs::remove_all(root);
}
