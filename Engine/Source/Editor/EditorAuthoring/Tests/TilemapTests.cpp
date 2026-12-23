// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/SceneEditing/SceneDocument.h"
#include "SagaEditor/SceneEditing/Tilemap.h"
#include "SagaEditor/Viewport/EditorRenderSceneSnapshot.h"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <vector>

namespace
{
namespace fs = std::filesystem;
using namespace SagaEditor;

/// A 2D scene with one object that holds `tilemap`.
fs::path WriteScene(const std::string& tilemap)
{
    const auto path = fs::temp_directory_path() / ("saga-tilemap-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".sagascene");
    std::ofstream(path, std::ios::binary)
        << R"({"schemaVersion":2,"sceneId":"layout","dimension":"2D","entities":[)"
        << R"({"entityId":"tiles","name":"Tiles","components":[)"
        << R"({"type":"Transform","position":[10,0,0],"rotation":[0,0,0,1],"scale":[1,1,1]},)"
        << tilemap << "]}]}";
    return path;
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
