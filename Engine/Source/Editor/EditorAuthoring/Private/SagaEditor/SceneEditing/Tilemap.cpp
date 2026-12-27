// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/SceneEditing/Tilemap.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <set>

namespace SagaEditor
{
namespace
{
using Json = nlohmann::json;

bool HasOnly(const Json& value, std::initializer_list<std::string_view> keys)
{
    for (const auto& [key, unused] : value.items())
        if (std::find(keys.begin(), keys.end(), key) == keys.end()) return false;
    return true;
}

bool NonEmpty(const Json& value, const char* key)
{
    return value.contains(key) && value[key].is_string() && !value[key].get_ref<const std::string&>().empty();
}

/// 0, 1 or 2 for the Background, Middle or Foreground layer; -1 otherwise.
int LayerIndex(const Json& value)
{
    if (!value.is_string()) return -1;
    const auto& name = value.get_ref<const std::string&>();
    return name == "Background" ? 0 : name == "Middle" ? 1 : name == "Foreground" ? 2 : -1;
}

/// A whole number within the cell limit.
bool Coordinate(const Json& value, const char* key)
{
    if (!value.contains(key) || !value[key].is_number()) return false;
    const auto number = value[key].get<double>();
    return std::isfinite(number) && std::floor(number) == number && std::fabs(number) <= kTilemapCellLimit;
}

bool InOrder(const TilemapCell& left, const TilemapCell& right)
{
    return left.y != right.y ? left.y < right.y : left.x < right.x;
}

Json TilesOf(const Tilemap& tilemap)
{
    auto tiles = Json::array();
    for (const auto& tile : tilemap.tiles)
    {
        tiles.push_back({{"materialAssetId", tile.materialAssetId}, {"meshAssetId", tile.meshAssetId},
                         {"name", tile.name}, {"solid", tile.solid}, {"tileId", tile.tileId}});
        // Written only when set, so older tilemaps keep their text.
        if (tile.oneWay) tiles.back()["oneWay"] = true;
        if (!tile.terrain.empty())
        {
            tiles.back()["terrain"] = tile.terrain;
            tiles.back()["edges"] = tile.edges;
            if (tile.corners != 0) tiles.back()["corners"] = tile.corners;
        }
    }
    return tiles;
}

Json CellsOf(const Tilemap& tilemap)
{
    auto cells = Json::array();
    for (const auto& cell : tilemap.cells)
        cells.push_back({{"tileId", cell.tileId}, {"x", cell.x}, {"y", cell.y}});
    return cells;
}

bool HoldsTerrain(const Tilemap& tilemap, int x, int y, const std::string& terrain)
{
    const auto* cell = tilemap.CellAt(x, y);
    const auto* tile = cell ? tilemap.FindTile(cell->tileId) : nullptr;
    return tile != nullptr && tile->terrain == terrain;
}

/// The sides of the cell at (x, y) whose neighbor holds the terrain `terrain`.
int JoinedSides(const Tilemap& tilemap, int x, int y, const std::string& terrain)
{
    return (HoldsTerrain(tilemap, x, y + 1, terrain) ? kTerrainUp : 0) |
           (HoldsTerrain(tilemap, x + 1, y, terrain) ? kTerrainRight : 0) |
           (HoldsTerrain(tilemap, x, y - 1, terrain) ? kTerrainDown : 0) |
           (HoldsTerrain(tilemap, x - 1, y, terrain) ? kTerrainLeft : 0);
}

/// The inside corners of the cell at (x, y): between two joined sides, a
/// diagonal neighbor without the terrain.
int InsideCorners(const Tilemap& tilemap, int x, int y, const std::string& terrain, int sides)
{
    const auto possible = TerrainCornersPossible(sides);
    return ((possible & 1) && !HoldsTerrain(tilemap, x + 1, y + 1, terrain) ? 1 : 0) |
           ((possible & 2) && !HoldsTerrain(tilemap, x + 1, y - 1, terrain) ? 2 : 0) |
           ((possible & 4) && !HoldsTerrain(tilemap, x - 1, y - 1, terrain) ? 4 : 0) |
           ((possible & 8) && !HoldsTerrain(tilemap, x - 1, y + 1, terrain) ? 8 : 0);
}

int SidesApart(int left, int right)
{
    int apart = 0;
    for (int bits = left ^ right; bits != 0; bits &= bits - 1) ++apart;
    return apart;
}

/// How far a tile is from the sides and inside corners a cell needs: one
/// side off counts more than every corner together.
int Distance(const TilemapTile& tile, int sides, int corners)
{
    return SidesApart(tile.edges, sides) * 8 + SidesApart(tile.corners, corners);
}

/// Saga's own tile of `terrain` with these sides and corners, or nullptr.
const TilemapTile* SagaTerrainTileFor(std::string_view terrain, int sides, int corners)
{
    for (const auto& tile : SagaTerrainTiles())
        if (tile.terrain == terrain && tile.edges == sides && tile.corners == corners) return &tile;
    return nullptr;
}

/// Gives each terrain cell among `cells` the tile of its terrain whose
/// sides, then inside corners, are closest to its neighbors, keeping its
/// own tile on a tie.
bool FitTerrain(Tilemap& tilemap, const std::set<std::pair<int, int>>& cells)
{
    bool changed = false;
    for (const auto& [x, y] : cells)
    {
        const auto* cell = tilemap.CellAt(x, y);
        const auto* found = cell ? tilemap.FindTile(cell->tileId) : nullptr;
        if (found == nullptr || found->terrain.empty()) continue;
        const auto terrain = found->terrain;
        const auto sides = JoinedSides(tilemap, x, y, terrain);
        const auto corners = InsideCorners(tilemap, x, y, terrain, sides);
        // A Saga terrain brings the inside corner it needs, once the tilemap
        // has its tile with those sides.
        if (corners != 0)
            if (const auto* plain = SagaTerrainTileFor(terrain, sides, 0); plain && tilemap.FindTile(plain->tileId))
                if (const auto* wanted = SagaTerrainTileFor(terrain, sides, corners);
                    wanted && !tilemap.FindTile(wanted->tileId))
                    tilemap.tiles.push_back(*wanted);
        const TilemapTile* best = tilemap.FindTile(cell->tileId);
        for (const auto& tile : tilemap.tiles)
            if (tile.terrain == terrain && Distance(tile, sides, corners) < Distance(*best, sides, corners))
                best = &tile;
        if (best->tileId == cell->tileId) continue;
        const auto at = std::lower_bound(tilemap.cells.begin(), tilemap.cells.end(), *cell, InOrder);
        at->tileId = best->tileId;
        changed = true;
    }
    return changed;
}
} // namespace

const TilemapTile* Tilemap::FindTile(std::string_view tileId) const noexcept
{
    const auto found = std::find_if(tiles.begin(), tiles.end(), [tileId](const auto& tile) { return tile.tileId == tileId; });
    return found == tiles.end() ? nullptr : &*found;
}

const TilemapCell* Tilemap::CellAt(int x, int y) const noexcept
{
    const TilemapCell probe{x, y, {}};
    const auto found = std::lower_bound(cells.begin(), cells.end(), probe, InOrder);
    return found != cells.end() && found->x == x && found->y == y ? &*found : nullptr;
}

std::string TilemapProblem(std::string_view componentJson)
{
    const auto component = Json::parse(componentJson, nullptr, false);
    if (!component.is_object() || !HasOnly(component, {"type", "cellSize", "tiles", "cells", "layer", "order"}) ||
        component.value("type", std::string{}) != "Tilemap")
        return "Tiles hold only a cell size, a layer and order, their tiles and their cells.";
    if (component.contains("layer") && LayerIndex(component["layer"]) < 0)
        return "Tiles sit in the Background, Middle or Foreground layer.";
    if (component.contains("order") && !Coordinate(component, "order"))
        return "Tiles need a whole number for their order.";
    if (!component.contains("cellSize") || !component["cellSize"].is_number() ||
        !std::isfinite(component["cellSize"].get<double>()) || component["cellSize"].get<double>() <= 0)
        return "Tiles need a cell size above zero.";
    if (!component.contains("tiles") || !component["tiles"].is_array())
        return "Tiles need a list of the tiles they can paint.";
    std::set<std::string> tileIds;
    for (const auto& tile : component["tiles"])
    {
        if (!tile.is_object() ||
            !HasOnly(tile, {"tileId", "name", "meshAssetId", "materialAssetId", "solid", "oneWay", "terrain", "edges",
                            "corners"}) ||
            !NonEmpty(tile, "tileId") || !NonEmpty(tile, "name") || !NonEmpty(tile, "meshAssetId") ||
            !NonEmpty(tile, "materialAssetId") || !tile.contains("solid") || !tile["solid"].is_boolean())
            return "Each tile needs an id, a name, a mesh, a material and whether it is solid.";
        if (tile.contains("oneWay") && (!tile["oneWay"].is_boolean() ||
                                        (tile["oneWay"].get<bool>() && !tile["solid"].get<bool>())))
            return "Only a solid tile can be one-way.";
        if (tile.contains("terrain") && !NonEmpty(tile, "terrain"))
            return "A tile's terrain has a name.";
        if (tile.contains("edges") && (!tile.contains("terrain") || !Coordinate(tile, "edges") ||
                                       tile["edges"].get<double>() < 0 || tile["edges"].get<double>() > 15))
            return "A terrain tile's edges are a whole number from 0 to 15.";
        if (tile.contains("corners") && (!tile.contains("terrain") || !Coordinate(tile, "corners") ||
                                         tile["corners"].get<double>() < 0 ||
                                         (tile["corners"].get<int>() & ~TerrainCornersPossible(tile.value("edges", 0))) != 0))
            return "A terrain tile's inside corners lie between two of its joined sides.";
        if (!tileIds.insert(tile["tileId"].get<std::string>()).second)
            return "Two tiles have the same id.";
    }
    if (!component.contains("cells") || !component["cells"].is_array())
        return "Tiles need a list of their cells.";
    std::set<std::pair<long long, long long>> places;
    for (const auto& cell : component["cells"])
    {
        if (!cell.is_object() || !HasOnly(cell, {"x", "y", "tileId"}) || !Coordinate(cell, "x") ||
            !Coordinate(cell, "y") || !NonEmpty(cell, "tileId"))
            return "Each cell needs whole numbers for x and y and the tile it holds.";
        if (!tileIds.contains(cell["tileId"].get<std::string>()))
            return "A cell holds a tile the tilemap does not have.";
        if (!places.insert({cell["x"].get<long long>(), cell["y"].get<long long>()}).second)
            return "Two cells are in the same place.";
    }
    return {};
}

std::optional<Tilemap> ReadTilemap(std::string_view componentJson)
{
    if (!TilemapProblem(componentJson).empty()) return std::nullopt;
    const auto component = Json::parse(componentJson);
    Tilemap tilemap;
    tilemap.cellSize = component["cellSize"].get<double>();
    if (component.contains("layer")) tilemap.layer = LayerIndex(component["layer"]);
    if (component.contains("order")) tilemap.order = component["order"].get<int>();
    for (const auto& tile : component["tiles"])
        tilemap.tiles.push_back({tile["tileId"].get<std::string>(), tile["name"].get<std::string>(),
                                 tile["meshAssetId"].get<std::string>(), tile["materialAssetId"].get<std::string>(),
                                 tile["solid"].get<bool>(), tile.value("oneWay", false),
                                 tile.value("terrain", std::string{}), tile.value("edges", 0),
                                 tile.value("corners", 0)});
    for (const auto& cell : component["cells"])
        tilemap.cells.push_back({cell["x"].get<int>(), cell["y"].get<int>(), cell["tileId"].get<std::string>()});
    std::sort(tilemap.cells.begin(), tilemap.cells.end(), InOrder);
    return tilemap;
}

std::string TilemapJson(const Tilemap& tilemap)
{
    Json component{{"cellSize", tilemap.cellSize}, {"cells", CellsOf(tilemap)}, {"tiles", TilesOf(tilemap)},
                   {"type", "Tilemap"}};
    static constexpr const char* kLayers[] = {"Background", "Middle", "Foreground"};
    if (tilemap.layer != 0 && tilemap.layer >= 0 && tilemap.layer <= 2) component["layer"] = kLayers[tilemap.layer];
    if (tilemap.order != 0) component["order"] = tilemap.order;
    return component.dump();
}

std::string TilemapCellsJson(const Tilemap& tilemap) { return CellsOf(tilemap).dump(); }

std::string TilemapTilesJson(const Tilemap& tilemap) { return TilesOf(tilemap).dump(); }

bool PaintTilemapCells(Tilemap& tilemap, std::span<const std::pair<int, int>> cells, std::string_view tileId)
{
    if (!tileId.empty() && !tilemap.FindTile(tileId)) return false;
    bool changed = false;
    // The painted cells and the cells around them fit their terrain after.
    std::set<std::pair<int, int>> touched;
    for (const auto& [x, y] : cells)
    {
        if (std::abs(x) > kTilemapCellLimit || std::abs(y) > kTilemapCellLimit) continue;
        const TilemapCell probe{x, y, std::string(tileId)};
        const auto at = std::lower_bound(tilemap.cells.begin(), tilemap.cells.end(), probe, InOrder);
        const bool there = at != tilemap.cells.end() && at->x == x && at->y == y;
        if (tileId.empty())
        {
            if (!there) continue;
            tilemap.cells.erase(at);
        }
        else if (there)
        {
            if (at->tileId == tileId) continue;
            at->tileId = std::string(tileId);
        }
        else tilemap.cells.insert(at, probe);
        changed = true;
        static constexpr std::pair<int, int> kAround[] = {{0, 0}, {0, 1}, {1, 0}, {0, -1}, {-1, 0},
                                                          {1, 1}, {1, -1}, {-1, -1}, {-1, 1}};
        for (const auto& [dx, dy] : kAround) touched.insert({x + dx, y + dy});
    }
    return FitTerrain(tilemap, touched) || changed;
}

std::pair<int, int> TilemapCellAt(const Tilemap& tilemap, double localX, double localY) noexcept
{
    const auto cell = [&tilemap](double value)
    {
        const auto at = std::floor(value / tilemap.cellSize + 0.5);
        return static_cast<int>(std::clamp(at, -static_cast<double>(kTilemapCellLimit),
                                           static_cast<double>(kTilemapCellLimit)));
    };
    return {cell(localX), cell(localY)};
}

Tilemap DefaultTilemap()
{
    Tilemap tilemap;
    const auto tile = [](const char* id, const char* name, bool solid) -> TilemapTile
    {
        const std::string shape = std::string("saga.primitive.tile-") + id;
        return {id, name, shape + ".mesh", shape + ".material", solid, false, {}, 0, 0};
    };
    tilemap.tiles = {tile("floor", "Floor", false), tile("wall", "Wall", true), tile("barrier", "Barrier", true),
                     tile("metal", "Metal", true), tile("grid", "Grid", false)};
    return tilemap;
}

const std::vector<TilemapTile>& SagaTerrainTiles()
{
    static const std::vector<TilemapTile> tiles = []
    {
        std::vector<TilemapTile> all;
        struct Terrain { const char* id; const char* name; bool solid; };
        static constexpr Terrain terrains[] = {
            {"grass", "Grass", false}, {"ground", "Ground", true}, {"water", "Water", true}};
        for (const auto& terrain : terrains)
            for (int edges = 0; edges < 16; ++edges)
            {
                const auto possible = TerrainCornersPossible(edges);
                // Every set of the inside corners these sides allow, none first.
                for (int corners = 0; corners < 16; ++corners)
                {
                    if ((corners & ~possible) != 0) continue;
                    auto id = std::string(terrain.id) + "-" + std::to_string(edges);
                    if (corners != 0) id += "-" + std::to_string(corners);
                    const auto picture = "saga.primitive.terrain-" + id;
                    all.push_back({id, terrain.name, picture + ".mesh", picture + ".material", terrain.solid, false,
                                   terrain.id, edges, corners});
                }
            }
        return all;
    }();
    return tiles;
}

bool AddSagaTerrain(Tilemap& tilemap, std::string_view terrain)
{
    bool added = false;
    for (const auto& tile : SagaTerrainTiles())
        if (tile.terrain == terrain && tile.corners == 0 && !tilemap.FindTile(tile.tileId))
        {
            tilemap.tiles.push_back(tile);
            added = true;
        }
    return added;
}

std::optional<std::uint32_t> SagaTileColor(std::string_view meshAssetId) noexcept
{
    // Saga's terrains, whichever of their 47 tiles it is.
    constexpr std::pair<std::string_view, std::uint32_t> terrains[] = {
        {"saga.primitive.terrain-grass-", 0x5FAE4Bu}, {"saga.primitive.terrain-ground-", 0x8C5E3Bu},
        {"saga.primitive.terrain-water-", 0x3F86D6u}};
    for (const auto& [prefix, color] : terrains)
        if (meshAssetId.starts_with(prefix) && meshAssetId.ends_with(".mesh")) return color;
    constexpr std::pair<std::string_view, std::uint32_t> colors[] = {
        {"saga.primitive.tile-floor.mesh", 0xDBE0E6u}, {"saga.primitive.tile-wall.mesh", 0x6B788Cu},
        {"saga.primitive.tile-barrier.mesh", 0x7399CCu}, {"saga.primitive.tile-metal.mesh", 0x8C949Eu},
        {"saga.primitive.tile-grid.mesh", 0xEDF0F2u}};
    for (const auto& [mesh, color] : colors)
        if (mesh == meshAssetId) return color;
    return std::nullopt;
}
} // namespace SagaEditor
