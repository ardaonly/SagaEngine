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

Json CellsOf(const Tilemap& tilemap)
{
    auto cells = Json::array();
    for (const auto& cell : tilemap.cells)
        cells.push_back({{"tileId", cell.tileId}, {"x", cell.x}, {"y", cell.y}});
    return cells;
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
        if (!tile.is_object() || !HasOnly(tile, {"tileId", "name", "meshAssetId", "materialAssetId", "solid", "oneWay"}) ||
            !NonEmpty(tile, "tileId") || !NonEmpty(tile, "name") || !NonEmpty(tile, "meshAssetId") ||
            !NonEmpty(tile, "materialAssetId") || !tile.contains("solid") || !tile["solid"].is_boolean())
            return "Each tile needs an id, a name, a mesh, a material and whether it is solid.";
        if (tile.contains("oneWay") && (!tile["oneWay"].is_boolean() ||
                                        (tile["oneWay"].get<bool>() && !tile["solid"].get<bool>())))
            return "Only a solid tile can be one-way.";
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
                                 tile["solid"].get<bool>(), tile.value("oneWay", false)});
    for (const auto& cell : component["cells"])
        tilemap.cells.push_back({cell["x"].get<int>(), cell["y"].get<int>(), cell["tileId"].get<std::string>()});
    std::sort(tilemap.cells.begin(), tilemap.cells.end(), InOrder);
    return tilemap;
}

std::string TilemapJson(const Tilemap& tilemap)
{
    auto tiles = Json::array();
    for (const auto& tile : tilemap.tiles)
    {
        tiles.push_back({{"materialAssetId", tile.materialAssetId}, {"meshAssetId", tile.meshAssetId},
                         {"name", tile.name}, {"solid", tile.solid}, {"tileId", tile.tileId}});
        // Written only when set, so older tilemaps keep their text.
        if (tile.oneWay) tiles.back()["oneWay"] = true;
    }
    Json component{{"cellSize", tilemap.cellSize}, {"cells", CellsOf(tilemap)}, {"tiles", std::move(tiles)},
                   {"type", "Tilemap"}};
    static constexpr const char* kLayers[] = {"Background", "Middle", "Foreground"};
    if (tilemap.layer != 0 && tilemap.layer >= 0 && tilemap.layer <= 2) component["layer"] = kLayers[tilemap.layer];
    if (tilemap.order != 0) component["order"] = tilemap.order;
    return component.dump();
}

std::string TilemapCellsJson(const Tilemap& tilemap) { return CellsOf(tilemap).dump(); }

bool PaintTilemapCells(Tilemap& tilemap, std::span<const std::pair<int, int>> cells, std::string_view tileId)
{
    if (!tileId.empty() && !tilemap.FindTile(tileId)) return false;
    bool changed = false;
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
    }
    return changed;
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
        return {id, name, shape + ".mesh", shape + ".material", solid};
    };
    tilemap.tiles = {tile("floor", "Floor", false), tile("wall", "Wall", true), tile("barrier", "Barrier", true),
                     tile("metal", "Metal", true), tile("grid", "Grid", false)};
    return tilemap;
}

std::optional<std::uint32_t> SagaTileColor(std::string_view meshAssetId) noexcept
{
    constexpr std::pair<std::string_view, std::uint32_t> colors[] = {
        {"saga.primitive.tile-floor.mesh", 0xDBE0E6u}, {"saga.primitive.tile-wall.mesh", 0x6B788Cu},
        {"saga.primitive.tile-barrier.mesh", 0x7399CCu}, {"saga.primitive.tile-metal.mesh", 0x8C949Eu},
        {"saga.primitive.tile-grid.mesh", 0xEDF0F2u}};
    for (const auto& [mesh, color] : colors)
        if (mesh == meshAssetId) return color;
    return std::nullopt;
}
} // namespace SagaEditor
