// SPDX-License-Identifier: MPL-2.0
/// @file SceneToolbar.h
/// @brief The bar over the scene: objects, whether the scene is 2D or 3D, the
///        four tools (and Paint and Erase in a 2D scene), snapping and the
///        view, as in the editor design.

#pragma once

#include "SagaEditor/Panels/WorldViewportPanel.h"

#include <QFrame>

#include <functional>
#include <string>
#include <vector>

class QLabel;
class QMenu;
class QToolButton;

namespace SagaEditor
{

/// What the scene bar shows. The viewport owns it; the bar only reflects it.
struct SceneToolbarState
{
    enum class Tool { Select, Move, Rotate, Scale, Paint, Erase };
    Tool tool = Tool::Select;
    /// The tile Paint puts down, as the scene's tilemap names it.
    std::string brushTile = "floor";
    std::string brushTileName = "Floor";
    bool twoDimensional = false;
    bool snap = false;
    float snapStep = 0.5f;
    ViewportMode view = ViewportMode::Perspective;
    bool hasScene = false;
    bool importingModel = false;
    bool foldlight = false;
};

/// One tile under Paint's arrow.
struct SceneToolbarTile
{
    std::string id;
    std::string name;
};

/// One object in the Objects menu; depth indents children under parents.
struct SceneToolbarObject
{
    std::string id;
    std::string name;
    int depth = 0;
};

class SceneToolbar final : public QFrame
{
public:
    explicit SceneToolbar(QWidget* parent = nullptr);

    /// Shows the state without calling any of the callbacks below.
    void Show(const SceneToolbarState& state);
    [[nodiscard]] const SceneToolbarState& State() const noexcept { return state_; }

    std::function<void(SceneToolbarState::Tool)> onTool;
    std::function<void()> onImportModel;
    /// Snap every drag (on) or only while Ctrl is held (off).
    std::function<void(bool snap)> onSnap;
    /// Adds the snapping and placement choices under Snap's arrow.
    std::function<void(QMenu* menu)> fillSnapMenu;
    std::function<void(ViewportMode view)> onView;
    /// Lists the open scene's objects when the Objects menu opens.
    std::function<std::vector<SceneToolbarObject>()> listObjects;
    std::function<void(const std::string& objectId)> onObject;
    /// Lists the tiles Paint can put down when its arrow opens (2D only).
    std::function<std::vector<SceneToolbarTile>()> listTiles;
    std::function<void(const std::string& tileId, const std::string& name)> onTile;

private:
    void BuildObjectsMenu();

    SceneToolbarState state_;
    QToolButton* objects_ = nullptr;
    /// Says whether the open scene is 2D or 3D. A scene is made one or the
    /// other and stays so; + Scene adds a scene of the other kind.
    QLabel* dimension_ = nullptr;
    QToolButton* importModel_ = nullptr;
    static constexpr int kTools = 6;
    QToolButton* tools_[kTools] = {};
    QToolButton* snap_ = nullptr;
    QToolButton* view_ = nullptr;
};

} // namespace SagaEditor
