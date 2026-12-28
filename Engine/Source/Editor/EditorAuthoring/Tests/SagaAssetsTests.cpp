// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Kit/SagaAssets.h"
#include "SagaEngine/Resources/Formats/StaticModel.h"

#include <nlohmann/json.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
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

TEST(SagaAssetsTests, ImportsTheShippedPearlMeshWithItsSurfaceAndRejectsTruncation)
{
    const auto catalog = SagaEditor::LoadSagaAssetCatalog(ShippedAssets());
    ASSERT_TRUE(catalog);
    const auto* pearl = catalog->Find("saga.pearl");
    ASSERT_TRUE(pearl);
    ASSERT_EQ(pearl->models.size(), 1u);
    const auto& entry = pearl->models.front();
    std::ifstream input(catalog->root / entry.file, std::ios::binary);
    ASSERT_TRUE(input);
    std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    std::string problem;
    const auto model = SagaEngine::Resources::ImportStaticModel(bytes, problem);
    ASSERT_TRUE(model) << problem;
    EXPECT_EQ(model->vertices.size(), 19314u);
    EXPECT_EQ(model->indices.size(), entry.triangles * 3u);
    EXPECT_DOUBLE_EQ(model->metallic, 0.0);
    EXPECT_DOUBLE_EQ(model->roughness, 0.47);
    ASSERT_GT(model->albedoImage.size(), 24u);
    EXPECT_EQ(model->albedoImage.front(), 0x89);
    bytes.pop_back();
    EXPECT_FALSE(SagaEngine::Resources::ImportStaticModel(bytes, problem));
    EXPECT_FALSE(problem.empty());
}

TEST(SagaAssetsTests, DroppedGlbUsesTheBytesAndNeverTheLocalPathAsItsIdentity)
{
    const auto root = TempFolder("glb");
    const auto file = root / "Sign.glb";
    const auto files = ShippedAssets() / "Saga/Models";
    fs::copy_file(files / "mix.medal.glb", file);
    const auto decode = [](const std::vector<std::uint8_t>&) -> std::optional<SagaEditor::SagaModelImage>
    {
        return SagaEditor::SagaModelImage{1, 1, {255, 255, 255, 255}};
    };
    std::string problem;
    auto first = SagaEditor::ImportGlbPart(file, decode, problem);
    ASSERT_TRUE(first) << problem;
    ASSERT_EQ(first->models.size(), 1u);
    EXPECT_FALSE(first->fits2D);
    EXPECT_EQ(first->displayName, "Sign");
    const auto& model = first->models.front();
    EXPECT_EQ(model.id, "glb.581b630416393c5c0f55070450bfcec4");
    const auto source = nlohmann::json::parse(model.assetJson);
    EXPECT_EQ(source["assetId"], model.id);
    EXPECT_EQ(source["kind"], "static-model");
    EXPECT_TRUE(source["geometry"].contains("indicesU32"));
    EXPECT_TRUE(source["material"].contains("albedo"));
    EXPECT_EQ(model.assetJson.find(root.filename().string()), std::string::npos);
    EXPECT_EQ(model.assetJson.find("Sign.glb"), std::string::npos);
    const auto renamed = root / "Other.GlB";
    fs::rename(file, renamed);
    auto other = SagaEditor::ImportGlbPart(renamed, decode, problem);
    ASSERT_TRUE(other) << problem;
    EXPECT_EQ(other->models.front().assetJson, model.assetJson);
    fs::copy_file(files / "mix.gift.glb", file);
    auto changed = SagaEditor::ImportGlbPart(file, decode, problem);
    ASSERT_TRUE(changed) << problem;
    EXPECT_NE(changed->models.front().id, model.id);
    EXPECT_FALSE(SagaEditor::ImportGlbPart(file, nullptr, problem));
    EXPECT_FALSE(problem.empty());
    fs::remove_all(root);
}

TEST(SagaAssetsTests, DroppedGlbRejectsMissingEmptyOversizedAndMalformedFiles)
{
    const auto root = TempFolder("bad-glb");
    const auto file = root / "Bad.glb";
    std::string problem;
    EXPECT_FALSE(SagaEditor::ImportGlbPart(file, nullptr, problem));
    std::ofstream(file, std::ios::binary).close();
    EXPECT_FALSE(SagaEditor::ImportGlbPart(file, nullptr, problem));
    fs::resize_file(file, 32U * 1024U * 1024U + 1U);
    EXPECT_FALSE(SagaEditor::ImportGlbPart(file, nullptr, problem));
    EXPECT_NE(problem.find("32 MiB"), std::string::npos);
    std::ofstream(file, std::ios::binary) << "broken";
    EXPECT_FALSE(SagaEditor::ImportGlbPart(file, nullptr, problem));
    EXPECT_FALSE(problem.empty());
    EXPECT_EQ(fs::file_size(file), 6u);
    fs::remove_all(root);
}

TEST(SagaAssetsTests, SimpleModelsKeepOneRootAndCanCancelBeforeOrAfterEncoding)
{
    const std::string triangle = "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
    const std::vector<std::uint8_t> obj(triangle.begin(), triangle.end());
    std::ifstream file(ShippedAssets() / "Saga/Models/mix.medal.glb", std::ios::binary);
    ASSERT_TRUE(file);
    const std::vector<std::uint8_t> glb{std::istreambuf_iterator<char>(file), {}};
    const auto decode = [](const std::vector<std::uint8_t>&) -> std::optional<SagaEditor::SagaModelImage>
    {
        return SagaEditor::SagaModelImage{1, 1, {255, 255, 255, 255}};
    };
    const auto check = [&](const char* name, const auto& bytes, const std::string& id)
    {
        SCOPED_TRACE(name);
        std::string problem;
        for (std::size_t stop = 0; stop <= 2; ++stop)
        {
            std::size_t next = 0;
            const auto part = SagaEditor::ImportModelPartBytes(name, bytes, decode, problem,
                [&](std::size_t done, std::size_t total)
                {
                    EXPECT_EQ(total, 1u);
                    EXPECT_EQ(done, next++);
                    return done != stop;
                });
            EXPECT_TRUE(problem.empty()) << problem;
            EXPECT_EQ(next, stop == 0 ? 1u : 2u);
            if (stop < 2)
            {
                EXPECT_FALSE(part);
                continue;
            }
            ASSERT_TRUE(part);
            EXPECT_FALSE(part->fits2D);
            ASSERT_EQ(part->models.size(), 1u);
            ASSERT_EQ(part->objects.size(), 1u);
            EXPECT_EQ(part->models.front().id, id);
            const auto& root = part->objects.front();
            EXPECT_FALSE(root.parent);
            EXPECT_EQ(root.name, "Boat");
            const auto components = nlohmann::json::parse(root.componentsJson);
            ASSERT_EQ(components.size(), 2u);
            EXPECT_EQ(components[0]["position"], nlohmann::json::array({0, 0, 0}));
            EXPECT_EQ(components[1]["meshAssetId"], id + ".mesh");
            EXPECT_EQ(components[1]["materialAssetId"], id + ".material");
        }
    };
    check("Boat.obj", obj, "obj.697b00ab13410c52a542d2e9c63711fc");
    check("Boat.glb", glb, "glb.581b630416393c5c0f55070450bfcec4");
}

TEST(SagaAssetsTests, ObjImportsQuadsRelativeIndicesAndUvSeamsWithoutReadingSidecars)
{
    const std::string quad =
        "# Exported quad\r\nmtllib ../outside.mtl\nusemtl Blue\n"
        "v 0 0 0\nv +1 0 0\nv 1 1 0\nv 0 1 0\n"
        "vt 0 0\nvt 1 0\nvt 1 1\nvt 0 1\nvn 0 0 2\n"
        "f -4/1/1 -3/2/1 -2/3/1 -1/4/1 # same normal\n"
        "f 1/4/1 2/2/1 3/3/1";
    std::string problem;
    const auto mesh = SagaEngine::Resources::ImportObjModel(quad, problem);
    ASSERT_TRUE(mesh) << problem;
    ASSERT_EQ(mesh->vertices.size(), 5u);
    EXPECT_EQ(mesh->indices, (std::vector<std::uint32_t>{0,1,2,0,2,3,4,1,2}));
    EXPECT_FLOAT_EQ(mesh->vertices[0][5], 1);
    EXPECT_FLOAT_EQ(mesh->vertices[0][7], 1);
    EXPECT_FLOAT_EQ(mesh->vertices[4][7], 0);
    EXPECT_TRUE(mesh->albedoImage.empty());
    const auto root = TempFolder("obj");
    const auto file = root / "Roof.OBJ";
    std::ofstream(file, std::ios::binary) << quad;
    auto part = SagaEditor::ImportLocalModelPart(file, nullptr, problem);
    ASSERT_TRUE(part) << problem;
    ASSERT_EQ(part->models.size(), 1u);
    EXPECT_EQ(part->displayName, "Roof");
    EXPECT_TRUE(part->models.front().id.starts_with("obj."));
    const auto source = nlohmann::json::parse(part->models.front().assetJson);
    EXPECT_EQ(source["geometry"]["indicesU32"].get<std::string>().size(), 48u);
    EXPECT_EQ(source["material"]["metallic"], 0);
    EXPECT_EQ(part->models.front().assetJson.find("outside.mtl"), std::string::npos);
    EXPECT_FALSE(SagaEditor::ImportGlbPart(file, nullptr, problem));
    const auto renamed = root / "Copy.obj";
    fs::rename(file, renamed);
    const auto copy = SagaEditor::ImportLocalModelPart(renamed, nullptr, problem);
    ASSERT_TRUE(copy) << problem;
    EXPECT_EQ(copy->models.front().assetJson, part->models.front().assetJson);
    fs::remove_all(root);
}

TEST(SagaAssetsTests, ObjGeneratesFlatNormalsAndRejectsDamagedFacesWithoutPartialMeshes)
{
    const std::string base = "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
    std::string problem;
    const auto mesh = SagaEngine::Resources::ImportObjModel(base, problem);
    ASSERT_TRUE(mesh) << problem;
    ASSERT_EQ(mesh->vertices.size(), 3u);
    EXPECT_FLOAT_EQ(mesh->vertices[2][5], 1);
    for (const auto* bad : {"f 0 2 3", "f 1 2 4", "f 1 1 1", "f -4 2 3", "v nan 0 0", "v 1e100 0 0",
                            "f 1//1 2//1 3//1", "f 1/1 2/1 3/1", "f 1/ 2 3", "f 1 2 3 1 2", "f 1 2",
                            "f 1 2 3 2", "f 1 2 3x", "vn 0 0 0", "v +-1 0 0", "l 1 2"})
    {
        EXPECT_FALSE(SagaEngine::Resources::ImportObjModel(base + bad, problem)) << bad;
        EXPECT_TRUE(problem.starts_with("OBJ line 5")) << problem;
    }
    EXPECT_FALSE(SagaEngine::Resources::ImportObjModel("v 0 0 0\n", problem));
    EXPECT_FALSE(SagaEngine::Resources::ImportObjModel(base + '\0', problem));
}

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
    EXPECT_FALSE(fs::exists(project / "Content" / "SagaAssets" / ".saga.pearl.copying"));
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

TEST(SagaAssetsTests, CopyingTheSameModelAgainReusesItsProjectRecord)
{
    const auto catalog = SagaEditor::LoadSagaAssetCatalog(ShippedAssets());
    ASSERT_TRUE(catalog);
    const auto* pearl = catalog->Find("saga.pearl");
    ASSERT_NE(pearl, nullptr);
    const auto project = TempFolder("same-model");
    const auto first =
        SagaEditor::ImportSagaAsset(*catalog, *pearl, project, SagaEditor::SagaAssetParts::Models);
    ASSERT_TRUE(first.failure.empty()) << first.failure;
    const auto folder = project / first.folder;
    const auto record = ReadJson(folder / "asset.json");
    EXPECT_EQ(record.at("id"), pearl->id);
    ASSERT_TRUE(fs::is_regular_file(folder / "saga.pearl.glb"));

    // Use a distinct time rather than relying on the filesystem's clock resolution.
    const auto model = folder / "saga.pearl.glb";
    fs::last_write_time(model, fs::last_write_time(model) - std::chrono::hours(1));
    const auto time = fs::last_write_time(model);
    const auto reopened = SagaEditor::LoadSagaAssetCatalog(ShippedAssets());
    ASSERT_TRUE(reopened);
    const auto* item = reopened->Find(pearl->id);
    ASSERT_NE(item, nullptr);
    ASSERT_TRUE(SagaEditor::ProjectHasSagaAsset(project, *item));
    const auto again =
        SagaEditor::ImportSagaAsset(*reopened, *item, project, SagaEditor::SagaAssetParts::Models);
    ASSERT_TRUE(again.failure.empty()) << again.failure;
    EXPECT_EQ(again.folder, first.folder);
    EXPECT_EQ(again.files, first.files);
    EXPECT_EQ(ReadJson(folder / "asset.json"), record);
    EXPECT_EQ(fs::last_write_time(model), time);
    fs::remove_all(project);
}

TEST(SagaAssetsTests, ChangingTheSelectionKeepsEditedAndUntrackedFiles)
{
    const auto catalog = SagaEditor::LoadSagaAssetCatalog(ShippedAssets());
    ASSERT_TRUE(catalog);
    const auto* pearl = catalog->Find("saga.pearl");
    ASSERT_NE(pearl, nullptr);
    const auto project = TempFolder("local-changes");
    const auto first =
        SagaEditor::ImportSagaAsset(*catalog, *pearl, project, SagaEditor::SagaAssetParts::Models);
    ASSERT_TRUE(first.failure.empty()) << first.failure;
    const auto folder = project / first.folder;
    const auto record = ReadJson(folder / "asset.json");
    const auto extra = folder / "notes.json";
    std::ofstream(extra) << R"({"note":"keep"})";
    const auto blocked = SagaEditor::ImportSagaAsset(*catalog, *pearl, project);
    EXPECT_FALSE(blocked.failure.empty());
    EXPECT_TRUE(blocked.files.empty());
    EXPECT_EQ(ReadJson(extra).at("note"), "keep");
    ASSERT_TRUE(fs::remove(extra));

    const auto model = folder / "saga.pearl.glb";
    std::ofstream(model, std::ios::binary) << "edited";
    const auto unchanged =
        SagaEditor::ImportSagaAsset(*catalog, *pearl, project, SagaEditor::SagaAssetParts::Models);
    EXPECT_FALSE(unchanged.failure.empty());
    const auto edited = SagaEditor::ImportSagaAsset(*catalog, *pearl, project);
    EXPECT_NE(edited.failure.find("saga.pearl.glb"), std::string::npos) << edited.failure;
    EXPECT_EQ(fs::file_size(model), 6u);
    EXPECT_EQ(ReadJson(folder / "asset.json"), record);
    EXPECT_FALSE(fs::exists(folder / "saga.pearl.png"));
    EXPECT_FALSE(fs::exists(folder.parent_path() / ".saga.pearl.copying"));
    fs::remove_all(project);
}

TEST(SagaAssetsTests, AForeignRecordAndAnInterruptedCopyAreNeverRemoved)
{
    const auto root = TinyCatalog("foreign", kAbcHash);
    const auto catalog = SagaEditor::LoadSagaAssetCatalog(root);
    ASSERT_TRUE(catalog);
    const auto& item = catalog->items.front();
    const auto project = TempFolder("foreign-project");
    const auto folder = project / SagaEditor::SagaAssetProjectFolder(item);
    const auto previous = folder.parent_path() / ".saga.one.copying" / "previous";
    fs::create_directories(previous);
    std::ofstream(previous / "keep.txt") << "keep";
    EXPECT_FALSE(SagaEditor::ImportSagaAsset(*catalog, item, project).failure.empty());
    EXPECT_FALSE(fs::exists(folder));
    EXPECT_TRUE(fs::is_regular_file(previous / "keep.txt"));

    fs::remove_all(previous.parent_path());
    ASSERT_TRUE(SagaEditor::ImportSagaAsset(*catalog, item, project).failure.empty());
    auto record = ReadJson(folder / "asset.json");
    ASSERT_TRUE(fs::remove(folder / "asset.json"));
    EXPECT_FALSE(SagaEditor::ImportSagaAsset(*catalog, item, project).failure.empty());
    EXPECT_TRUE(fs::is_regular_file(folder / "one.png"));
    record["id"] = "another.asset";
    std::ofstream(folder / "asset.json") << record.dump();
    EXPECT_FALSE(SagaEditor::ProjectHasSagaAsset(project, item));
    EXPECT_FALSE(SagaEditor::ImportSagaAsset(*catalog, item, project).failure.empty());
    EXPECT_EQ(ReadJson(folder / "asset.json"), record);
    fs::remove_all(project);
    fs::remove_all(root);
}

TEST(SagaAssetsTests, DifferentSourceFoldersCannotOverwriteOneProjectFile)
{
    const auto root = TinyCatalog("collision", kAbcHash);
    auto catalog = SagaEditor::LoadSagaAssetCatalog(root);
    ASSERT_TRUE(catalog);
    auto& item = catalog->items.front();
    auto second = item.costumes.front();
    second.file = "other/ONE.png";
    fs::create_directories(root / "other");
    std::ofstream(root / second.file, std::ios::binary) << "abc";
    item.costumes.push_back(second);
    const auto project = TempFolder("collision-project");
    const auto result = SagaEditor::ImportSagaAsset(*catalog, item, project);
    EXPECT_NE(result.failure.find("duplicate"), std::string::npos) << result.failure;
    EXPECT_FALSE(fs::exists(project / "Content"));
    fs::remove_all(project);
    fs::remove_all(root);
}

TEST(SagaAssetsTests, APictureBecomesSpritesFrameByFrameWithItsPixelsKeptSharp)
{
    // Three frames of 2 by 2: red, see-through, blue.
    const auto decode = [](const std::vector<std::uint8_t>&) -> std::optional<SagaEditor::SagaModelImage>
    {
        SagaEditor::SagaModelImage image{6, 2, {}};
        for (std::uint32_t y = 0; y < 2; ++y)
            for (std::uint32_t x = 0; x < 6; ++x)
            {
                const auto frame = x / 2;
                image.rgba8.insert(image.rgba8.end(), {static_cast<std::uint8_t>(frame == 0 ? 255 : 0), 0,
                    static_cast<std::uint8_t>(frame == 2 ? 255 : 0), static_cast<std::uint8_t>(frame == 1 ? 0 : 255)});
            }
        return image;
    };
    const std::vector<std::uint8_t> png{0x89, 'P', 'N', 'G'};
    SagaEditor::SpriteImportOptions options;
    options.columns = 3;
    std::string problem;
    const auto part = SagaEditor::ImportSpritePartBytes("Hero.png", png, decode, options, problem);
    ASSERT_TRUE(part) << problem;
    EXPECT_EQ(part->displayName, "Hero");
    EXPECT_TRUE(part->fits2D);
    // The empty middle frame is left out.
    ASSERT_EQ(part->models.size(), 2u);
    EXPECT_TRUE(part->models[0].id.ends_with("-1"));
    EXPECT_TRUE(part->models[1].id.ends_with("-3"));
    const auto source = nlohmann::json::parse(part->models[0].assetJson);
    EXPECT_EQ(source["assetId"], part->models[0].id);
    EXPECT_EQ(source["kind"], "static-model");
    EXPECT_EQ(source["material"]["surface"], "sprite");
    // Tiny art is enlarged without smoothing: 2 pixels become 256.
    EXPECT_EQ(source["material"]["albedo"]["width"], 256);
    EXPECT_EQ(source["material"]["albedo"]["height"], 256);
    ASSERT_EQ(part->objects.size(), 1u);
    EXPECT_EQ(part->objects.front().kind, "Sprite");
    const auto components = nlohmann::json::parse(part->objects.front().componentsJson);
    ASSERT_EQ(components.size(), 3u);
    EXPECT_EQ(components[1]["type"], "Sprite");
    EXPECT_EQ(components[1]["spriteAssetId"], part->models[0].id);
    EXPECT_EQ(components[1]["layer"], "Middle");
    // The frames play in order as its first animation.
    EXPECT_EQ(components[2]["type"], "SpriteAnimation");
    EXPECT_EQ(components[2]["playing"], "idle");
    ASSERT_EQ(components[2]["clips"][0]["frames"].size(), 2u);
    EXPECT_EQ(components[2]["clips"][0]["frames"][1], part->models[1].id);

    // A strip of square frames is cut on its own.
    SagaEditor::SpriteImportOptions strip;
    strip.columns = 0;
    const auto cut = SagaEditor::ImportSpritePartBytes("Hero.png", png, decode, strip, problem);
    ASSERT_TRUE(cut) << problem;
    EXPECT_EQ(cut->models.size(), 2u);
    const auto single = [](const std::vector<std::uint8_t>&) -> std::optional<SagaEditor::SagaModelImage>
    { return SagaEditor::SagaModelImage{3, 2, std::vector<std::uint8_t>(24, 255)}; };
    const auto whole = SagaEditor::ImportSpritePartBytes("Wide.png", png, single, strip, problem);
    ASSERT_TRUE(whole) << problem;
    EXPECT_EQ(whole->models.size(), 1u);
    EXPECT_EQ(nlohmann::json::parse(whole->objects.front().componentsJson).size(), 2u);

    // The same picture cut the same way is the same sprite; cut another way,
    // another one.
    const auto again = SagaEditor::ImportSpritePartBytes("Copy.PNG", png, decode, options, problem);
    ASSERT_TRUE(again) << problem;
    EXPECT_EQ(again->models[0].id, part->models[0].id);
    options.pixelArt = false;
    const auto smooth = SagaEditor::ImportSpritePartBytes("Hero.png", png, decode, options, problem);
    ASSERT_TRUE(smooth) << problem;
    EXPECT_NE(smooth->models[0].id, part->models[0].id);
    EXPECT_EQ(nlohmann::json::parse(smooth->models[0].assetJson)["material"]["albedo"]["width"], 2);

    options.columns = 4; // 6 pixels do not split into 4 frames.
    EXPECT_FALSE(SagaEditor::ImportSpritePartBytes("Hero.png", png, decode, options, problem));
    EXPECT_FALSE(problem.empty());
    options.columns = 1;
    EXPECT_FALSE(SagaEditor::ImportSpritePartBytes("Hero.jpg", png, decode, options, problem));
    EXPECT_FALSE(SagaEditor::ImportSpritePartBytes("Hero.png", png, nullptr, options, problem));
    options.pixelsPerUnit = 0;
    EXPECT_FALSE(SagaEditor::ImportSpritePartBytes("Hero.png", png, decode, options, problem));
    const auto clear = [](const std::vector<std::uint8_t>&) -> std::optional<SagaEditor::SagaModelImage>
    { return SagaEditor::SagaModelImage{1, 1, {0, 0, 0, 0}}; };
    options.pixelsPerUnit = 100;
    EXPECT_FALSE(SagaEditor::ImportSpritePartBytes("Clear.png", png, clear, options, problem));
    EXPECT_FALSE(problem.empty());
}
