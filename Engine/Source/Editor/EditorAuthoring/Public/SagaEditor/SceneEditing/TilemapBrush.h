// SPDX-License-Identifier: MPL-2.0

#pragma once

#include "SagaEditor/Gizmos/TransformGizmo.h"
#include "SagaEditor/SceneEditing/Tilemap.h"
#include "SagaEditor/Viewport/ViewportRay.h"

#include <SagaEngine/Math/Transform.h>

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace SagaEditor
{
class SceneDocument;
class UndoRedoStack;
class ViewportCamera;

/// The Paint and Erase tools of a 2D scene. The brush paints one tile, or
/// erases when its tile is empty, on the tilemap of the chosen object when
/// that object has one, else on the scene's first tilemap. With none, the
/// first stroke makes a "Tiles" object at the scene's origin with Saga's
/// tiles. A stroke gathers the cells the pointer passes over and changes
/// them in one undoable step when it ends.
///
/// The brush keeps no pointer into the scene: each call names it again.
class TilemapBrush
{
public:
    explicit TilemapBrush(std::string tileId);

    [[nodiscard]] const std::string& TileId() const noexcept { return tileId_; }
    [[nodiscard]] bool Erasing() const noexcept { return tileId_.empty(); }

    /// Points at the cell under `ray`, for the outline. Nothing outside a
    /// 2D scene or when the ray misses the tilemap's plane.
    void Hover(const SceneDocument& scene, std::string_view chosenEntityId, const ViewportRay& ray);
    void ClearHover() noexcept { hover_.reset(); }

    /// Starts a stroke at `ray`. False, with a Message, outside a 2D scene.
    bool Begin(const SceneDocument& scene, std::string_view chosenEntityId, const ViewportRay& ray);
    /// Adds the cell under `ray` to the stroke.
    void Add(const ViewportRay& ray);
    [[nodiscard]] bool Drawing() const noexcept { return drawing_; }
    [[nodiscard]] const std::vector<std::pair<int, int>>& StrokeCells() const noexcept { return stroke_; }

    /// Ends the stroke and changes its cells as one step. The id of the
    /// tilemap's object when the scene changed; nothing, with a Message
    /// when there is something to say, when it did not.
    std::optional<std::string> Finish(SceneDocument& scene, UndoRedoStack& journal);
    void Cancel() noexcept;

    [[nodiscard]] const std::string& Message() const noexcept { return message_; }

    /// The stroke's cells and the hovered cell as outlines on the screen.
    [[nodiscard]] std::vector<TransformGizmoLine> Overlay(const ViewportCamera& camera,
        float width, float height, float pixelScale) const;

private:
    /// Picks the tilemap the brush works on and remembers its grid.
    bool Target(const SceneDocument& scene, std::string_view chosenEntityId);
    [[nodiscard]] std::optional<std::pair<int, int>> CellUnder(const ViewportRay& ray) const;

    std::string tileId_;
    std::optional<std::string> entityId_; ///< Nothing: a new tilemap will be made.
    std::string targetJson_;              ///< The tilemap's JSON when it was read.
    Tilemap tilemap_;
    SagaEngine::Math::AffineTransform world_{};
    bool targeted_ = false;
    bool drawing_ = false;
    std::vector<std::pair<int, int>> stroke_;
    std::optional<std::pair<int, int>> last_; ///< The cell the pointer was last over.
    std::optional<std::pair<int, int>> hover_;
    std::string message_;
};

/// The tiles the brush paints with on this scene: those of the tilemap it
/// would pick, else Saga's own.
[[nodiscard]] std::vector<TilemapTile> TilemapBrushTiles(const SceneDocument& scene,
                                                         std::string_view chosenEntityId);
} // namespace SagaEditor
