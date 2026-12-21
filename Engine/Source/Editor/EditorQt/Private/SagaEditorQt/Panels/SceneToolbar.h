// SPDX-License-Identifier: MPL-2.0
/// @file SceneToolbar.h
/// @brief The bar over the scene: objects, 2D or 3D, the four tools, snapping
///        and the view, as in the editor design.

#pragma once

#include "SagaEditor/Panels/WorldViewportPanel.h"

#include <QFrame>

#include <functional>
#include <string>
#include <vector>

class QMenu;
class QToolButton;

namespace SagaEditor
{

/// What the scene bar shows. The viewport owns it; the bar only reflects it.
struct SceneToolbarState
{
    enum class Tool { Select, Move, Rotate, Scale };
    Tool tool = Tool::Select;
    bool twoDimensional = false;
    bool snap = false;
    float snapStep = 0.5f;
    ViewportMode view = ViewportMode::Perspective;
    bool hasScene = false;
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
    std::function<void(bool twoDimensional)> onDimension;
    /// Snap every drag (on) or only while Ctrl is held (off).
    std::function<void(bool snap)> onSnap;
    /// Adds the snapping and placement choices under Snap's arrow.
    std::function<void(QMenu* menu)> fillSnapMenu;
    std::function<void(ViewportMode view)> onView;
    /// Lists the open scene's objects when the Objects menu opens.
    std::function<std::vector<SceneToolbarObject>()> listObjects;
    std::function<void(const std::string& objectId)> onObject;

private:
    void BuildObjectsMenu();

    SceneToolbarState state_;
    QToolButton* objects_ = nullptr;
    QToolButton* dimension_ = nullptr;
    QToolButton* tools_[4] = {};
    QToolButton* snap_ = nullptr;
    QToolButton* view_ = nullptr;
};

} // namespace SagaEditor
