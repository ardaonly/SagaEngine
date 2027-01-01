// SPDX-License-Identifier: MPL-2.0
/// @file WorldViewportPanel.h
/// @brief World viewport panel — 3D scene view with camera controls.
///
/// Qt-free header. All widget internals (paintEvent, mouse events, etc.)
/// live in the Impl (WorldViewportPanel.cpp) — the Qt surface stays fully
/// contained inside the backend.

#pragma once

#include "SagaEditor/Panels/GpuTimingsPanel.h"
#include "SagaEditor/Panels/IPanel.h"
#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace SagaEditor
{
struct ViewportCameraPose;
class EditorDocumentWorkspace;
class SelectionManager;
class UndoRedoStack;

// ─── Viewport Mode ────────────────────────────────────────────────────────────

enum class ViewportMode : uint8_t { Perspective, Top, Front, Right };

// ─── World Viewport Panel ─────────────────────────────────────────────────────

/// Renders the 3D world view.
/// In perspective, WASD moves, Q/E changes height, Shift boosts speed and
/// right drag looks around. Right + wheel adjusts speed. The wheel alone zooms.
/// 1/2/3 select move, rotate and scale; the scene bar adds Select. Hold Ctrl when dragging to snap.
/// F frames the selected subtrees. Home frames all visible scene geometry.
class WorldViewportPanel : public IPanel
{
public:
    WorldViewportPanel();
    ~WorldViewportPanel() override;

    // ─── IPanel ───────────────────────────────────────────────────────────────
    [[nodiscard]] PanelId     GetPanelId()      const override;
    [[nodiscard]] std::string GetTitle()        const override;
    [[nodiscard]] QWidget*    Widget() const noexcept override;
    /// The scene bar (objects, 2D or 3D, the tools, snapping and the view)
    /// over the scene. The editor docks this; Widget() stays the bare scene.
    [[nodiscard]] QWidget*    DockWidget() const noexcept override;

    /// Runs an editor command by id, such as switching the scene to 2D.
    void SetCommandRunner(std::function<void(const std::string&)> run);

    /// Called on the UI thread after a current build. An empty path clears derived previews.
    void SetContentListener(std::function<void(const std::filesystem::path&)> listener);

    /// A strip over the scene that says why the game did not start, with
    /// Try again (the Play command) and Open run log for the log file.
    void ShowPlayProblem(const std::string& message, const std::filesystem::path& log);
    void HidePlayProblem();
    [[nodiscard]] bool PlayProblemShown() const noexcept;

    /// The one line under the scene while the Code Box is closed: what the
    /// selected object runs, and a button that opens it there. An empty
    /// text takes the line away.
    void SetBehaviorLine(const std::string& text, const std::string& button,
                         std::function<void()> open);
    [[nodiscard]] bool BehaviorLineShown() const noexcept;

    /// Draws a distance setting in the scene: a ring of `meters` around the
    /// object with its value on a label, on the ground in 3D and on the
    /// screen's plane in 2D. No value takes the ring away.
    void ShowRange(const std::string& sceneEntityId, std::optional<float> meters);
    [[nodiscard]] std::string RangeEntity() const;
    [[nodiscard]] float RangeMeters() const noexcept;
    /// Draws corners around an object of the open scene, as while its name is
    /// being picked in the blocks. An empty id takes them away.
    void PointAt(const std::string& sceneEntityId);
    [[nodiscard]] std::string PointedEntity() const;

    /// Places a part by pointing: a mark follows the pointer on the scene's
    /// surfaces, or on the ground (the screen's plane in 2D), turned with R
    /// (Shift+R the other way). A left click calls `place` with the point
    /// and the turn in degrees; it ends placing unless Shift is held or
    /// `place` says no. A right click or Esc ends it without placing.
    /// `ended` is called whenever placing ends. `footprint` sizes the mark.
    /// A card dragged from the Kit (KitPanel's card mime type) moves the
    /// mark and a drop places it. With `giveToObject`, Alt+click or an Alt
    /// drop on an object gives that object what is placed instead: it gets
    /// the object's scene id and says whether it took it.
    void BeginPlacing(std::function<bool(const std::array<float, 3>& position, float turnDegrees)> place,
                      std::function<void()> ended = {}, float footprint = 1.0f,
                      std::function<bool(const std::string& sceneEntityId)> giveToObject = {});
    /// Where a part would stand under the middle of the view: on the
    /// surface there, or on the ground (the screen's plane in 2D).
    [[nodiscard]] std::optional<std::array<float, 3>> CentrePoint();
    void CancelPlacing();
    [[nodiscard]] bool Placing() const noexcept;

    /// Paints `tileId` on a 2D scene's tiles, as the scene bar's Paint does,
    /// or erases with an empty id. Nothing in a 3D scene. Another tool or
    /// Esc ends it. `tileName` is how the scene bar names the tile.
    void PaintTiles(const std::string& tileId, const std::string& tileName = {});
    /// The tile being painted ("" while erasing), or nothing.
    [[nodiscard]] std::optional<std::string> TileBrush() const;

    void OnInit()     override;
    void OnShutdown() override;

    // ─── Camera ───────────────────────────────────────────────────────────────
    void                        SetViewportMode(ViewportMode mode);
    [[nodiscard]] ViewportMode  GetViewportMode() const noexcept;
    [[nodiscard]] ViewportCameraPose GetCameraPose() const noexcept;
    void SetDocumentWorkspace(EditorDocumentWorkspace* workspace) noexcept;
    void SetSelectionManager(SelectionManager* selection) noexcept;
    /// Where gizmo drags are recorded. Without it the gizmo only draws.
    void SetUndoRedoStack(UndoRedoStack* journal) noexcept;

    // ─── Lighting preview ─────────────────────────────────────────────────────
    /// Lights scenes that have no directional light with a stand-in sun.
    /// It is never saved into the scene. On by default.
    void SetPreviewSunEnabled(bool enabled);
    [[nodiscard]] bool PreviewSunEnabled() const noexcept;

    // ─── GPU timings ──────────────────────────────────────────────────────────
    /// What the viewport's renderer measured on the GPU, a few frames behind.
    [[nodiscard]] GpuTimingsSnapshot GpuTimings() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace SagaEditor
