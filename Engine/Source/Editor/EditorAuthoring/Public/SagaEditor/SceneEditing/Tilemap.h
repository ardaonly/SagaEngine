// SPDX-License-Identifier: MPL-2.0

#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace SagaEditor
{
/// A Tilemap component holds a grid of tiles on its object's X/Y plane, the
/// plane a 2D scene is drawn on. Its JSON in the scene file:
///
///     {"type":"Tilemap","cellSize":1,
///      "tiles":[{"tileId":"wall","name":"Wall","meshAssetId":"...","materialAssetId":"...","solid":true}],
///      "cells":[{"x":0,"y":0,"tileId":"wall"}]}
///
/// The cell (x, y) is centered at (x * cellSize, y * cellSize, 0) in the
/// object's own space and is cellSize wide on every axis. Each tile names
/// the mesh and material it is drawn with; a sprite's picture draws it as a
/// sprite, in the tilemap's "layer" ("Background", the default, "Middle" or
/// "Foreground") and "order" (0 by default). A solid tile also blocks
/// bodies, and a solid tile with "oneWay" true holds bodies from above only,
/// in a 2D scene. A tile can belong to a "terrain", such as "grass", and say
/// by its "edges" which of its sides join more of that terrain: 1 up, 2
/// right, 4 down, 8 left, added up. Painting a terrain fits each cell it
/// touches, and the cells around them, with the tile of that terrain whose
/// edges match its neighbors, so edges and corners draw themselves. Its
/// "corners" name the inside corners where two joined sides meet but the
/// cell between them holds none of the terrain: 1 up and right, 2 right and
/// down, 4 down and left, 8 left and up. One
/// tile fills a cell. The packager turns every cell into
/// an object of its own under the tilemap's object, and the solid cells into
/// as few boxes as the grid allows, so the runtime plays it with the meshes
/// and colliders it already has.
struct TilemapTile
{
    std::string tileId;          ///< "wall", unique in the tilemap.
    std::string name;            ///< "Wall", as the editor shows it.
    std::string meshAssetId;
    std::string materialAssetId;
    bool solid = false;          ///< Blocks bodies, as a wall does.
    bool oneWay = false;         ///< Solid from above only, as a ledge is (2D).
    std::string terrain;         ///< "grass": tiles that join up as one; empty for none.
    int edges = 0;               ///< Sides that join the terrain: 1 up, 2 right, 4 down, 8 left.
    int corners = 0;             ///< Inside corners: 1 up-right, 2 right-down, 4 down-left, 8 left-up.

    bool operator==(const TilemapTile&) const = default;
};

struct TilemapCell
{
    int x = 0;
    int y = 0;
    std::string tileId;

    bool operator==(const TilemapCell&) const = default;
};

struct Tilemap
{
    double cellSize = 1.0;
    /// Where tiles drawn as sprites sit among the sprites: 0 Background,
    /// 1 Middle, 2 Foreground, and their order inside that layer.
    int layer = 0;
    int order = 0;
    std::vector<TilemapTile> tiles;
    /// In y, then x order, one per cell.
    std::vector<TilemapCell> cells;

    [[nodiscard]] const TilemapTile* FindTile(std::string_view tileId) const noexcept;
    [[nodiscard]] const TilemapCell* CellAt(int x, int y) const noexcept;

    bool operator==(const Tilemap&) const = default;
};

/// The largest cell coordinate either way, so a cell's place stays exact.
inline constexpr int kTilemapCellLimit = 100000;

/// Empty when a Tilemap component's JSON follows the rules above; otherwise
/// what is wrong with it, in plain words.
[[nodiscard]] std::string TilemapProblem(std::string_view componentJson);

/// The tilemap a component's JSON holds, or nothing when it breaks the rules.
[[nodiscard]] std::optional<Tilemap> ReadTilemap(std::string_view componentJson);

/// The component JSON for a tilemap, cells in y, then x order.
[[nodiscard]] std::string TilemapJson(const Tilemap& tilemap);

/// The "cells" value of the component alone, as SetComponentProperty takes it.
[[nodiscard]] std::string TilemapCellsJson(const Tilemap& tilemap);

/// The "tiles" value of the component alone, as SetComponentProperty takes it.
[[nodiscard]] std::string TilemapTilesJson(const Tilemap& tilemap);

/// The sides of each terrain tile: up, right, down and left.
inline constexpr int kTerrainUp = 1;
inline constexpr int kTerrainRight = 2;
inline constexpr int kTerrainDown = 4;
inline constexpr int kTerrainLeft = 8;

/// The inside corners a tile with these joined sides can have: each needs
/// both of the sides it lies between.
[[nodiscard]] constexpr int TerrainCornersPossible(int edges) noexcept
{
    return ((edges & kTerrainUp) && (edges & kTerrainRight) ? 1 : 0) |
           ((edges & kTerrainRight) && (edges & kTerrainDown) ? 2 : 0) |
           ((edges & kTerrainDown) && (edges & kTerrainLeft) ? 4 : 0) |
           ((edges & kTerrainLeft) && (edges & kTerrainUp) ? 8 : 0);
}

/// Puts `tileId` in each cell given, over what was there; an empty `tileId`
/// erases them. Cells past kTilemapCellLimit and tiles the tilemap does not
/// have are left alone. Then every terrain cell painted or erased next to,
/// diagonally too, takes the tile of its terrain that fits its neighbors
/// best: its sides first, then its inside corners. A tilemap that has one
/// of Saga's terrain tiles with those sides gets the inside-corner tile it
/// needs from Saga. True when a cell changed.
bool PaintTilemapCells(Tilemap& tilemap, std::span<const std::pair<int, int>> cells,
                       std::string_view tileId);

/// The cell a point on the object's X/Y plane, in its own space, falls in.
[[nodiscard]] std::pair<int, int> TilemapCellAt(const Tilemap& tilemap, double localX, double localY) noexcept;

/// A tilemap with the tiles Saga ships with (Floor, Wall, Barrier, Metal and
/// Grid, drawn with the built-in tile shapes) and no cells yet.
[[nodiscard]] Tilemap DefaultTilemap();

/// The terrains Saga ships with, 47 tiles each, one for every way its sides
/// and inside corners can join: Grass to walk on, seen from above; Ground,
/// solid earth with grass on top, for a level seen from the side; and
/// Water, which stops whoever walks into it. Drawn with built-in pictures;
/// a tile with no inside corner is "<terrain>-<edges>", one with them
/// "<terrain>-<edges>-<corners>".
[[nodiscard]] const std::vector<TilemapTile>& SagaTerrainTiles();

/// Adds the sixteen tiles of Saga's terrain `terrain` with no inside corner
/// that the tilemap doesn't have yet; painting brings the others as they
/// are needed. True when it added any.
bool AddSagaTerrain(Tilemap& tilemap, std::string_view terrain);

/// The color (0xRRGGBB) a tile of Saga's own is drawn in, for its card in
/// the Kit; nothing for any other tile. The packager's built-in tile
/// shapes (ContentCompiler.cs) give the same colors.
[[nodiscard]] std::optional<std::uint32_t> SagaTileColor(std::string_view meshAssetId) noexcept;
} // namespace SagaEditor
