// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/SceneEditing/TilemapBrush.h"

#include "SagaEditor/SceneEditing/SceneDocument.h"
#include "SagaEditor/SceneEditing/SceneDocumentTransaction.h"
#include "SagaEditor/Viewport/EditorRenderSceneSnapshot.h"
#include "SagaEditor/Viewport/ViewportCamera.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace SagaEditor
{
namespace
{
using SagaEngine::Math::Vec3;

constexpr std::uint32_t kAccent = 0xFFFF5E1Fu; ///< #1F5EFF, the editor's one accent (ABGR).
constexpr std::uint32_t kErase = 0xFF4545D6u;  ///< #D64545, the editor's red (ABGR).
constexpr std::uint32_t kShade = 0x66191513u;  ///< A faint dark edge under the outline.
/// A long stroke still draws; past this many cells only the newest show.
constexpr std::size_t kOutlinedCells = 2000;

/// Saga's own terrain tile `tileId`, or nullptr.
const TilemapTile* SagaTerrainTile(std::string_view tileId)
{
    for (const auto& tile : SagaTerrainTiles())
        if (tile.tileId == tileId) return &tile;
    return nullptr;
}

const SceneComponentReadModel* TilemapOf(const SceneEntityReadModel& entity)
{
    for (const auto& component : entity.components)
        if (component.type == "Tilemap") return &component;
    return nullptr;
}

/// The chosen object when it holds a tilemap, else the scene's first one.
const SceneEntityReadModel* PickTilemap(const SceneDocument& scene, std::string_view chosenEntityId)
{
    if (!chosenEntityId.empty())
        if (const auto* chosen = scene.FindEntity(chosenEntityId); chosen && TilemapOf(*chosen))
            return chosen;
    for (const auto& entity : scene.Entities())
        if (TilemapOf(entity)) return &entity;
    return nullptr;
}
} // namespace

TilemapBrush::TilemapBrush(std::string tileId) : tileId_(std::move(tileId)) {}

bool TilemapBrush::Target(const SceneDocument& scene, std::string_view chosenEntityId)
{
    if (scene.Dimension() != SceneDimension::TwoD)
    {
        targeted_ = false;
        return false;
    }
    const auto* entity = PickTilemap(scene, chosenEntityId);
    if (!entity)
    {
        if (targeted_ && !entityId_) return true;
        entityId_.reset();
        targetJson_.clear();
        tilemap_ = DefaultTilemap();
        world_ = {};
        targeted_ = true;
        return true;
    }
    const auto& json = TilemapOf(*entity)->canonicalProperties;
    world_ = SceneEntityWorldTransform(scene, entity->entityId);
    if (targeted_ && entityId_ == entity->entityId && json == targetJson_) return true;
    auto read = ReadTilemap(json);
    if (!read)
    {
        targeted_ = false;
        return false;
    }
    entityId_ = entity->entityId;
    targetJson_ = json;
    tilemap_ = std::move(*read);
    targeted_ = true;
    return true;
}

std::optional<std::pair<int, int>> TilemapBrush::CellUnder(const ViewportRay& ray) const
{
    const auto normal = world_.zAxis.TryNormalize(1e-6f);
    if (!normal) return std::nullopt;
    const auto along = IntersectRayPlane(ray, world_.position, *normal);
    if (!along || !(*along >= 0.0f) || !std::isfinite(*along)) return std::nullopt;
    const Vec3 hit = ray.origin + ray.direction * *along;
    const auto inverse = world_.TryInverse();
    if (!inverse) return std::nullopt;
    const Vec3 local = inverse->TransformPoint(hit);
    const auto cell = TilemapCellAt(tilemap_, local.x, local.y);
    if (std::abs(cell.first) > kTilemapCellLimit || std::abs(cell.second) > kTilemapCellLimit)
        return std::nullopt;
    return cell;
}

void TilemapBrush::Hover(const SceneDocument& scene, std::string_view chosenEntityId, const ViewportRay& ray)
{
    if (!drawing_ && !Target(scene, chosenEntityId))
    {
        hover_.reset();
        return;
    }
    hover_ = CellUnder(ray);
}

bool TilemapBrush::Begin(const SceneDocument& scene, std::string_view chosenEntityId, const ViewportRay& ray)
{
    message_.clear();
    Cancel();
    if (scene.Dimension() != SceneDimension::TwoD)
    {
        message_ = "Tiles are painted in a 2D scene.";
        return false;
    }
    if (!Target(scene, chosenEntityId))
    {
        message_ = "These tiles cannot be read. Fix them in the inspector first.";
        return false;
    }
    if (!Erasing() && !tilemap_.FindTile(tileId_) && !SagaTerrainTile(tileId_))
    {
        message_ = "This tilemap has no " + tileId_ + " tile.";
        return false;
    }
    if (Erasing() && !entityId_)
    {
        message_ = "There are no tiles to erase yet.";
        return false;
    }
    drawing_ = true;
    Add(ray);
    return true;
}

void TilemapBrush::Add(const ViewportRay& ray)
{
    if (!drawing_) return;
    const auto cell = CellUnder(ray);
    hover_ = cell;
    if (!cell) return;
    const auto keep = [this](std::pair<int, int> at)
    { if (std::find(stroke_.begin(), stroke_.end(), at) == stroke_.end()) stroke_.push_back(at); };
    // A quick drag skips cells between two pointer moves: fill the line.
    if (last_)
    {
        auto [x, y] = *last_;
        const int dx = std::abs(cell->first - x), sx = x < cell->first ? 1 : -1;
        const int dy = -std::abs(cell->second - y), sy = y < cell->second ? 1 : -1;
        int error = dx + dy;
        while (x != cell->first || y != cell->second)
        {
            const int twice = 2 * error;
            if (twice >= dy) { error += dy; x += sx; }
            if (twice <= dx) { error += dx; y += sy; }
            keep({x, y});
        }
    }
    keep(*cell);
    last_ = cell;
}

void TilemapBrush::Cancel() noexcept
{
    drawing_ = false;
    stroke_.clear();
    last_.reset();
}

std::optional<std::string> TilemapBrush::Finish(SceneDocument& scene, UndoRedoStack& journal)
{
    message_.clear();
    if (!drawing_) return std::nullopt;
    const auto cells = std::move(stroke_);
    Cancel();
    if (cells.empty()) return std::nullopt;

    // Paint over the tilemap as it is now, in case it changed during the stroke.
    Tilemap painted = DefaultTilemap();
    if (entityId_)
    {
        const auto* entity = scene.FindEntity(*entityId_);
        const auto* component = entity ? TilemapOf(*entity) : nullptr;
        auto read = component ? ReadTilemap(component->canonicalProperties) : std::nullopt;
        if (!read)
        {
            message_ = "These tiles changed while you painted. Try again.";
            targeted_ = false;
            return std::nullopt;
        }
        painted = std::move(*read);
    }
    // Saga's terrains come into the tilemap the first time they are painted,
    // and their inside corners as painting needs them.
    const auto tilesBefore = painted.tiles.size();
    if (!Erasing() && !painted.FindTile(tileId_))
        if (const auto* terrain = SagaTerrainTile(tileId_)) (void)AddSagaTerrain(painted, terrain->terrain);
    if (!PaintTilemapCells(painted, cells, tileId_)) return std::nullopt;
    const bool newTiles = painted.tiles.size() != tilesBefore;

    SceneDocumentTransaction transaction(scene, journal);
    if (entityId_)
    {
        const bool changed = newTiles
            ? transaction.SetTilemapContents(*entityId_, painted)
            : transaction.SetComponentProperty(*entityId_, "Tilemap", "cells", TilemapCellsJson(painted));
        if (!changed)
        {
            message_ = "The tiles could not be changed.";
            return std::nullopt;
        }
        return entityId_;
    }
    auto created = transaction.CreateEntity("Tiles", std::nullopt,
        R"([{"type":"Transform","position":[0,0,0],"rotation":[0,0,0,1],"scale":[1,1,1]},)" +
        TilemapJson(painted) + "]");
    if (!created) message_ = "The tiles could not be added to the scene.";
    targeted_ = false; // The next stroke paints on the new tilemap.
    return created;
}

std::vector<TransformGizmoLine> TilemapBrush::Overlay(const ViewportCamera& camera,
    float width, float height, float pixelScale) const
{
    std::vector<TransformGizmoLine> lines;
    if (!targeted_) return lines;
    const float scale = std::max(1.0f, pixelScale);
    const std::uint32_t color = Erasing() ? kErase : kAccent;
    const auto half = static_cast<float>(tilemap_.cellSize) / 2.0f;
    std::vector<TransformGizmoLine> marks;
    const auto outline = [&](const std::pair<int, int>& cell, float thickness)
    {
        const float x = static_cast<float>(cell.first * tilemap_.cellSize);
        const float y = static_cast<float>(cell.second * tilemap_.cellSize);
        const std::array<Vec3, 4> corners{
            world_.TransformPoint({x - half, y - half, 0.0f}), world_.TransformPoint({x + half, y - half, 0.0f}),
            world_.TransformPoint({x + half, y + half, 0.0f}), world_.TransformPoint({x - half, y + half, 0.0f})};
        for (std::size_t at = 0; at < corners.size(); ++at)
        {
            const auto from = WorldToScreen(camera, corners[at], width, height);
            const auto to = WorldToScreen(camera, corners[(at + 1) % corners.size()], width, height);
            if (from && to) marks.push_back({*from, *to, color, thickness * scale});
        }
    };
    const std::size_t first = stroke_.size() > kOutlinedCells ? stroke_.size() - kOutlinedCells : 0;
    for (std::size_t at = first; at < stroke_.size(); ++at) outline(stroke_[at], 1.5f);
    if (hover_) outline(*hover_, 2.0f);
    lines.reserve(marks.size() * 2);
    for (const auto& mark : marks) lines.push_back({mark.from, mark.to, kShade, mark.thickness + 2.0f * scale});
    lines.insert(lines.end(), marks.begin(), marks.end());
    return lines;
}

std::vector<TilemapTile> TilemapBrushTiles(const SceneDocument& scene, std::string_view chosenEntityId)
{
    std::vector<TilemapTile> tiles = DefaultTilemap().tiles;
    if (const auto* entity = PickTilemap(scene, chosenEntityId))
    {
        auto read = ReadTilemap(TilemapOf(*entity)->canonicalProperties);
        if (!read) return {};
        tiles = std::move(read->tiles);
    }
    // Saga's terrains can be painted on any tilemap, and each terrain is one
    // choice: painting picks which of its tiles each cell takes.
    std::vector<TilemapTile> offered;
    std::vector<std::string> terrains;
    const auto offer = [&](const TilemapTile& tile)
    {
        if (!tile.terrain.empty())
        {
            if (std::find(terrains.begin(), terrains.end(), tile.terrain) != terrains.end()) return;
            terrains.push_back(tile.terrain);
        }
        offered.push_back(tile);
    };
    for (const auto& tile : tiles) offer(tile);
    for (const auto& tile : SagaTerrainTiles()) offer(tile);
    return offered;
}
} // namespace SagaEditor
