// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/SceneEditing/SceneDocument.h"
#include "SagaEditor/SceneEditing/Tilemap.h"
#include "SagaEditor/SceneEditing/TilemapBrush.h"
#include "SagaEditor/Viewport/EditorRenderSceneSnapshot.h"
#include "SagaEditor/Viewport/ViewportCamera.h"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <vector>

namespace
{
namespace fs = std::filesystem;
using namespace SagaEditor;

/// A 2D scene with one object that holds `tilemap`, or a scene made before
/// tiles (schema 1) with one plain object when `tilemap` is empty.
fs::path WriteScene(const std::string& tilemap, const char* dimension = "2D")
{
    const auto path = fs::temp_directory_path() / ("saga-tilemap-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".sagascene");
    std::ofstream file(path, std::ios::binary);
    file << R"({"schemaVersion":)" << (tilemap.empty() ? 1 : 2) << R"(,"sceneId":"layout","dimension":")"
         << dimension << R"(","entities":[)";
    if (tilemap.empty())
        file << R"({"entityId":"thing","name":"Thing","components":[)"
             << R"({"type":"Transform","position":[0,0,0],"rotation":[0,0,0,1],"scale":[1,1,1]}]}]})";
    else
        file << R"({"entityId":"tiles","name":"Tiles","components":[)"
             << R"({"type":"Transform","position":[10,0,0],"rotation":[0,0,0,1],"scale":[1,1,1]},)"
             << tilemap << "]}]}";
    return path;
}

/// Looking straight down at the X/Y plane from in front, as a 2D scene is seen.
ViewportRay At(float x, float y) { return {{x, y, 10.0f}, {0.0f, 0.0f, -1.0f}}; }

std::optional<Tilemap> TilemapIn(const SceneDocument& scene, std::string_view entityId)
{
    const auto* entity = scene.FindEntity(entityId);
    if (!entity) return std::nullopt;
    for (const auto& component : entity->components)
        if (component.type == "Tilemap") return ReadTilemap(component.canonicalProperties);
    return std::nullopt;
}
} // namespace

TEST(TilemapTests, ATilemapKeepsOneTileACellInRowOrder)
{
    auto tilemap = DefaultTilemap();
    ASSERT_NE(tilemap.FindTile("wall"), nullptr);
    EXPECT_TRUE(tilemap.FindTile("wall")->solid);
    EXPECT_FALSE(tilemap.FindTile("floor")->solid);
    EXPECT_EQ(tilemap.FindTile("wall")->meshAssetId, "saga.primitive.tile-wall.mesh");

    const std::vector<std::pair<int, int>> row{{2, 0}, {0, 0}, {1, 0}, {0, -1}};
    EXPECT_TRUE(PaintTilemapCells(tilemap, row, "wall"));
    ASSERT_EQ(tilemap.cells.size(), 4U);
    EXPECT_EQ(tilemap.cells.front(), (TilemapCell{0, -1, "wall"}));
    EXPECT_EQ(tilemap.cells.back(), (TilemapCell{2, 0, "wall"}));
    EXPECT_FALSE(PaintTilemapCells(tilemap, row, "wall")) << "painting the same tile again changes nothing";
    const std::vector<std::pair<int, int>> one{{1, 0}};
    EXPECT_TRUE(PaintTilemapCells(tilemap, one, "floor"));
    EXPECT_EQ(tilemap.CellAt(1, 0)->tileId, "floor");
    EXPECT_TRUE(PaintTilemapCells(tilemap, one, ""));
    EXPECT_EQ(tilemap.CellAt(1, 0), nullptr) << "an empty tile erases";
    EXPECT_FALSE(PaintTilemapCells(tilemap, one, "lava")) << "a tile the tilemap lacks is not painted";
    const std::vector<std::pair<int, int>> far{{kTilemapCellLimit + 1, 0}};
    EXPECT_FALSE(PaintTilemapCells(tilemap, far, "wall"));

    tilemap.cellSize = 2;
    EXPECT_EQ(TilemapCellAt(tilemap, 2.9, -1.1), (std::pair<int, int>{1, -1}));
    EXPECT_EQ(TilemapCellAt(tilemap, -0.9, 0.9), (std::pair<int, int>{0, 0}));

    const auto read = ReadTilemap(TilemapJson(tilemap));
    ASSERT_TRUE(read.has_value());
    EXPECT_EQ(*read, tilemap) << "the JSON holds the whole tilemap";
}

TEST(TilemapTests, TheRulesNameWhatIsWrong)
{
    EXPECT_TRUE(TilemapProblem(TilemapJson(DefaultTilemap())).empty());
    auto tilemap = DefaultTilemap();
    tilemap.cellSize = 0;
    EXPECT_EQ(TilemapProblem(TilemapJson(tilemap)), "Tiles need a cell size above zero.");
    EXPECT_EQ(TilemapProblem(
        R"({"type":"Tilemap","cellSize":1,"tiles":[],"cells":[{"x":0,"y":0,"tileId":"wall"}]})"),
        "A cell holds a tile the tilemap does not have.");
    const std::string wall =
        R"({"tileId":"wall","name":"Wall","meshAssetId":"m","materialAssetId":"t","solid":true})";
    EXPECT_EQ(TilemapProblem(R"({"type":"Tilemap","cellSize":1,"tiles":[)" + wall + "," + wall +
        R"(],"cells":[]})"), "Two tiles have the same id.");
    EXPECT_EQ(TilemapProblem(R"({"type":"Tilemap","cellSize":1,"tiles":[)" + wall +
        R"(],"cells":[{"x":0,"y":0,"tileId":"wall"},{"x":0,"y":0,"tileId":"wall"}]})"),
        "Two cells are in the same place.");
    EXPECT_EQ(TilemapProblem(R"({"type":"Tilemap","cellSize":1,"tiles":[)" + wall +
        R"(],"cells":[{"x":0.5,"y":0,"tileId":"wall"}]})"),
        "Each cell needs whole numbers for x and y and the tile it holds.");
    EXPECT_FALSE(TilemapProblem(R"({"type":"Tilemap","cellSize":1,"tiles":[],"cells":[],"layer":1})").empty());
    EXPECT_FALSE(ReadTilemap("not json").has_value());

    // Tiles drawn as sprites sit in a layer; a ledge is solid from above only.
    const std::string ledge =
        R"({"tileId":"ledge","name":"Ledge","meshAssetId":"m","materialAssetId":"t","solid":true,"oneWay":true})";
    const auto layered = ReadTilemap(R"({"type":"Tilemap","cellSize":1,"layer":"Foreground","order":-2,"tiles":[)" +
        ledge + R"(],"cells":[{"x":0,"y":0,"tileId":"ledge"}]})");
    ASSERT_TRUE(layered.has_value());
    EXPECT_EQ(layered->layer, 2);
    EXPECT_EQ(layered->order, -2);
    EXPECT_TRUE(layered->FindTile("ledge")->oneWay);
    EXPECT_EQ(ReadTilemap(TilemapJson(*layered)), layered) << "the JSON keeps the layer, order and one-way tiles";
    EXPECT_EQ(TilemapJson(DefaultTilemap()).find("layer"), std::string::npos) << "defaults are not written";
    EXPECT_EQ(TilemapProblem(R"({"type":"Tilemap","cellSize":1,"layer":"Sky","tiles":[],"cells":[]})"),
        "Tiles sit in the Background, Middle or Foreground layer.");
    const std::string hole =
        R"({"tileId":"hole","name":"Hole","meshAssetId":"m","materialAssetId":"t","solid":false,"oneWay":true})";
    EXPECT_EQ(TilemapProblem(R"({"type":"Tilemap","cellSize":1,"tiles":[)" + hole + R"(],"cells":[]})"),
        "Only a solid tile can be one-way.");
}

TEST(TilemapTests, ASceneOpensATilemapPaintsItAndDrawsEachCell)
{
    auto tilemap = DefaultTilemap();
    const std::vector<std::pair<int, int>> cells{{0, 0}, {1, 0}};
    ASSERT_TRUE(PaintTilemapCells(tilemap, cells, "wall"));
    tilemap.cellSize = 2;
    const auto path = WriteScene(TilemapJson(tilemap));
    SceneDocument scene(path);
    ASSERT_TRUE(scene.Load()) << (scene.Diagnostics().empty() ? "" : scene.Diagnostics().front().message);

    auto snapshot = BuildEditorRenderSceneSnapshot(scene);
    ASSERT_TRUE(snapshot.Succeeded());
    ASSERT_EQ(snapshot.snapshot.entities.size(), 2U);
    for (const auto& drawn : snapshot.snapshot.entities)
    {
        EXPECT_EQ(drawn.sceneEntityId, "tiles") << "a cell picks as the tilemap's object";
        EXPECT_EQ(drawn.meshArtifactId, "saga.primitive.tile-wall.mesh");
        EXPECT_FLOAT_EQ(drawn.worldTransform.xAxis.x, 2.0f) << "a cell is as wide as the cell size";
    }
    EXPECT_FLOAT_EQ(snapshot.snapshot.entities[0].worldTransform.position.x, 10.0f);
    EXPECT_FLOAT_EQ(snapshot.snapshot.entities[1].worldTransform.position.x, 12.0f);

    // Painting changes the cells alone, as one undoable change.
    const std::vector<std::pair<int, int>> more{{0, 1}};
    ASSERT_TRUE(PaintTilemapCells(tilemap, more, "floor"));
    ASSERT_TRUE(scene.SetComponentProperty("tiles", "Tilemap", "cells", TilemapCellsJson(tilemap)));
    snapshot = BuildEditorRenderSceneSnapshot(scene);
    ASSERT_EQ(snapshot.snapshot.entities.size(), 3U);
    EXPECT_FALSE(scene.SetComponentProperty("tiles", "Tilemap", "cells",
        R"([{"x":0,"y":0,"tileId":"lava"}])")) << "the scene refuses a tile it does not have";
    ASSERT_TRUE(scene.Undo());
    EXPECT_EQ(BuildEditorRenderSceneSnapshot(scene).snapshot.entities.size(), 2U);
    fs::remove(path);
}

TEST(TilemapTests, TheBrushMakesTilesPaintsThemAndErasesThemOneStrokeAStep)
{
    const auto path = WriteScene("");
    SceneDocument scene(path);
    ASSERT_TRUE(scene.Load());
    UndoRedoStack journal;

    // The first stroke on a scene with no tiles makes them, at the origin,
    // though the scene was made before tiles.
    TilemapBrush wall("wall");
    ASSERT_TRUE(wall.Begin(scene, "thing", At(0.2f, 0.1f)));
    wall.Add(At(0.4f, -0.3f)); // the same cell again
    wall.Add(At(2.1f, 0.2f)); // a quick drag still fills the cell between
    EXPECT_EQ(wall.StrokeCells().size(), 3U);
    const auto made = wall.Finish(scene, journal);
    ASSERT_TRUE(made.has_value()) << wall.Message();
    EXPECT_EQ(scene.FindEntity(*made)->name, "Tiles");
    ASSERT_TRUE(TilemapIn(scene, *made));
    EXPECT_EQ(TilemapIn(scene, *made)->cells.size(), 3U);
    EXPECT_EQ(BuildEditorRenderSceneSnapshot(scene).snapshot.entities.size(), 3U);

    // The next stroke paints on those tiles, not on new ones.
    TilemapBrush floor("floor");
    ASSERT_TRUE(floor.Begin(scene, "", At(1.0f, 0.0f)));
    floor.Add(At(1.0f, 1.0f));
    ASSERT_EQ(floor.Finish(scene, journal), made);
    EXPECT_EQ(TilemapIn(scene, *made)->CellAt(1, 0)->tileId, "floor");
    EXPECT_EQ(TilemapIn(scene, *made)->cells.size(), 4U);

    TilemapBrush erase("");
    EXPECT_TRUE(erase.Erasing());
    ASSERT_TRUE(erase.Begin(scene, *made, At(0.0f, 0.0f)));
    ASSERT_EQ(erase.Finish(scene, journal), made);
    EXPECT_EQ(TilemapIn(scene, *made)->CellAt(0, 0), nullptr);
    EXPECT_EQ(TilemapIn(scene, *made)->cells.size(), 3U);

    // Each stroke is one step back.
    journal.Undo();
    EXPECT_EQ(TilemapIn(scene, *made)->cells.size(), 4U);
    journal.Undo();
    EXPECT_EQ(TilemapIn(scene, *made)->CellAt(1, 0)->tileId, "wall");
    journal.Undo();
    EXPECT_EQ(scene.FindEntity(*made), nullptr) << "undoing the first stroke takes the tiles away";

    TilemapBrush lava("lava");
    EXPECT_FALSE(lava.Begin(scene, "", At(0.0f, 0.0f)));
    EXPECT_EQ(lava.Message(), "This tilemap has no lava tile.");
    EXPECT_FALSE(erase.Begin(scene, "", At(0.0f, 0.0f))) << "with no tiles there is nothing to erase";
    fs::remove(path);
}

TEST(TilemapTests, TheBrushFollowsTheTilemapsPlaceAndKeepsTo2D)
{
    auto tilemap = DefaultTilemap();
    tilemap.cellSize = 2;
    const auto path = WriteScene(TilemapJson(tilemap));
    SceneDocument scene(path);
    ASSERT_TRUE(scene.Load());
    UndoRedoStack journal;
    EXPECT_EQ(TilemapBrushTiles(scene, "").size(), DefaultTilemap().tiles.size());

    // The tilemap's object stands at x = 10 and its cells are 2 wide.
    TilemapBrush metal("metal");
    metal.Hover(scene, "", At(13.1f, -0.9f));
    EXPECT_FALSE(metal.Overlay(ViewportCamera{}, 800, 600, 1).empty()) << "the hovered cell is outlined";
    ASSERT_TRUE(metal.Begin(scene, "", At(13.1f, -0.9f)));
    ASSERT_EQ(metal.Finish(scene, journal), std::optional<std::string>("tiles"));
    ASSERT_NE(TilemapIn(scene, "tiles")->CellAt(2, 0), nullptr);
    fs::remove(path);

    const auto flat = WriteScene("", "3D");
    SceneDocument deep(flat);
    ASSERT_TRUE(deep.Load());
    EXPECT_FALSE(metal.Begin(deep, "", At(0, 0)));
    EXPECT_EQ(metal.Message(), "Tiles are painted in a 2D scene.");
    fs::remove(flat);
}
