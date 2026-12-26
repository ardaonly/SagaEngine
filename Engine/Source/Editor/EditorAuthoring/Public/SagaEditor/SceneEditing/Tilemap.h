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
/// in a 2D scene. One tile fills a cell. The packager turns every cell into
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

/// Puts `tileId` in each cell given, over what was there; an empty `tileId`
/// erases them. Cells past kTilemapCellLimit and tiles the tilemap does not
/// have are left alone. True when a cell changed.
bool PaintTilemapCells(Tilemap& tilemap, std::span<const std::pair<int, int>> cells,
                       std::string_view tileId);

/// The cell a point on the object's X/Y plane, in its own space, falls in.
[[nodiscard]] std::pair<int, int> TilemapCellAt(const Tilemap& tilemap, double localX, double localY) noexcept;

/// A tilemap with the tiles Saga ships with (Floor, Wall, Barrier, Metal and
/// Grid, drawn with the built-in tile shapes) and no cells yet.
[[nodiscard]] Tilemap DefaultTilemap();

/// The color (0xRRGGBB) a tile of Saga's own is drawn in, for its card in
/// the Kit; nothing for any other tile. The packager's built-in tile
/// shapes (ContentCompiler.cs) give the same colors.
[[nodiscard]] std::optional<std::uint32_t> SagaTileColor(std::string_view meshAssetId) noexcept;
} // namespace SagaEditor
