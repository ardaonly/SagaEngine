// SPDX-License-Identifier: MPL-2.0
/// @file SceneToolbar.cpp
/// @brief The bar over the scene, as in the editor design.

#include "SceneToolbar.h"

#include "SagaEditorQt/EditorIcons.h"
#include "SagaEditorQt/EditorStyle.h"

#include <QActionGroup>
#include <QButtonGroup>
#include <QHBoxLayout>
#include <QMenu>
#include <QTimer>
#include <QToolButton>

namespace SagaEditor
{
namespace
{
QString ViewName(ViewportMode view)
{
    switch (view)
    {
        case ViewportMode::Perspective: return QStringLiteral("Perspective");
        case ViewportMode::Top: return QStringLiteral("Top");
        case ViewportMode::Front: return QStringLiteral("Front");
        case ViewportMode::Right: return QStringLiteral("Right");
    }
    return QStringLiteral("Perspective");
}

QString StepText(float step)
{
    return QString::number(static_cast<double>(step), 'g', 3) + QStringLiteral(" m");
}

QToolButton* MakeButton(QWidget* parent, const char* objectName, const QString& text,
                        const QString& tip)
{
    auto* button = new QToolButton(parent);
    button->setObjectName(QString::fromLatin1(objectName));
    button->setText(text);
    button->setToolTip(tip);
    button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    button->setIconSize(QSize(16, 16));
    button->setCursor(Qt::PointingHandCursor);
    button->setFocusPolicy(Qt::NoFocus); // keys stay with the scene
    SetButtonKind(button, "sceneTool");
    return button;
}

void Icon(QToolButton* button, EditorIcon icon, EditorIconColor color = EditorIconColor::Mono)
{
    BindThemedIcon(button, [button](const QIcon& drawn) { button->setIcon(drawn); }, icon,
                   EditorIconSurface::Theme, color);
}

/// A button that opens its menu with a click and shows no arrow of Qt's own;
/// the design's chevron is part of its text.
void Dropdown(QToolButton* button, QMenu* menu)
{
    button->setMenu(menu);
    button->setPopupMode(QToolButton::InstantPopup);
    button->setProperty("dropdown", true);
}
} // namespace

SceneToolbar::SceneToolbar(QWidget* parent) : QFrame(parent)
{
    setObjectName(QStringLiteral("SagaSceneToolbar"));
    setAttribute(Qt::WA_StyledBackground, true);
    SetStyleRole(this, "sceneToolbar");
    auto* row = new QHBoxLayout(this);
    row->setContentsMargins(8, 4, 8, 4);
    row->setSpacing(2);

    objects_ = MakeButton(this, "SagaSceneObjects", QStringLiteral("Objects  \u25BE"),
                          QStringLiteral("Find and select an object in the scene"));
    Icon(objects_, EditorIcon::Folder, EditorIconColor::Category);
    auto* objectsMenu = new QMenu(objects_);
    QObject::connect(objectsMenu, &QMenu::aboutToShow, this, [this] { BuildObjectsMenu(); });
    Dropdown(objects_, objectsMenu);
    row->addWidget(objects_);

    dimension_ = MakeButton(this, "SagaSceneDimension", QStringLiteral("3D  \u25BE"),
                            QStringLiteral("Make this a 2D or a 3D scene"));
    auto* dimensionMenu = new QMenu(dimension_);
    auto* dimensions = new QActionGroup(dimensionMenu);
    for (const bool flat : {false, true})
    {
        QAction* choice = dimensionMenu->addAction(flat ? QStringLiteral("2D scene")
                                                        : QStringLiteral("3D scene"));
        choice->setCheckable(true);
        choice->setData(flat);
        dimensions->addAction(choice);
        QObject::connect(choice, &QAction::triggered, this, [this, flat]
        {
            if (flat != state_.twoDimensional && onDimension)
                onDimension(flat);
        });
    }
    Dropdown(dimension_, dimensionMenu);
    QObject::connect(dimensionMenu, &QMenu::aboutToShow, this, [this, dimensionMenu]
    {
        for (QAction* choice : dimensionMenu->actions())
            choice->setChecked(choice->data().toBool() == state_.twoDimensional);
    });
    row->addWidget(dimension_);

    auto* divider = new QFrame(this);
    SetStyleRole(divider, "sceneDivider");
    divider->setFixedSize(1, 20);
    row->addSpacing(6);
    row->addWidget(divider);
    row->addSpacing(6);

    struct ToolInfo { const char* name; const char* text; const char* tip; EditorIcon icon; };
    const ToolInfo tools[] = {
        {"SagaSceneSelect", "Select", "Select: click objects to choose them", EditorIcon::Select},
        {"SagaSceneMove", "Move", "Move the selected objects (1 or W)", EditorIcon::Move},
        {"SagaSceneRotate", "Rotate", "Rotate the selected objects (2 or E)", EditorIcon::Rotate},
        {"SagaSceneScale", "Scale", "Scale the selected objects (3 or R)", EditorIcon::Scale},
        {"SagaScenePaint", "Paint", "", EditorIcon::SnapGrid},
        {"SagaSceneErase", "Erase", "Erase tiles: click or drag over them. Esc goes back to Select.",
         EditorIcon::Delete},
    };
    auto* group = new QButtonGroup(this);
    group->setExclusive(true);
    for (int index = 0; index < kTools; ++index)
    {
        auto* button = MakeButton(this, tools[index].name, QString::fromLatin1(tools[index].text),
                                  QString::fromLatin1(tools[index].tip));
        button->setCheckable(true);
        Icon(button, tools[index].icon);
        group->addButton(button, index);
        tools_[index] = button;
        row->addWidget(button);
        QObject::connect(button, &QToolButton::clicked, this, [this, index]
        {
            const auto tool = static_cast<SceneToolbarState::Tool>(index);
            if (tool != state_.tool && onTool)
                onTool(tool);
        });
    }
    // Paint's arrow picks the tile it puts down.
    QToolButton* paint = tools_[static_cast<int>(SceneToolbarState::Tool::Paint)];
    auto* tileMenu = new QMenu(paint);
    QObject::connect(tileMenu, &QMenu::aboutToShow, this, [this, tileMenu]
    {
        tileMenu->clear();
        const auto list = listTiles ? listTiles() : std::vector<SceneToolbarTile>{};
        for (const SceneToolbarTile& tile : list)
        {
            QAction* choice = tileMenu->addAction(QString::fromStdString(tile.name));
            choice->setCheckable(true);
            choice->setChecked(tile.id == state_.brushTile);
            QObject::connect(choice, &QAction::triggered, this, [this, id = tile.id, name = tile.name]
            { if (onTile) onTile(id, name); });
        }
        if (list.empty()) tileMenu->addAction(QStringLiteral("No tiles"))->setEnabled(false);
    });
    paint->setMenu(tileMenu);
    paint->setPopupMode(QToolButton::MenuButtonPopup);

    auto* divider2 = new QFrame(this);
    SetStyleRole(divider2, "sceneDivider");
    divider2->setFixedSize(1, 20);
    row->addSpacing(6);
    row->addWidget(divider2);
    row->addSpacing(6);

    snap_ = MakeButton(this, "SagaSceneSnap", QStringLiteral("Snap"), {});
    Icon(snap_, EditorIcon::SnapGrid);
    snap_->setCheckable(true);
    auto* snapMenu = new QMenu(snap_);
    QObject::connect(snapMenu, &QMenu::aboutToShow, this, [this, snapMenu]
    {
        snapMenu->clear();
        QAction* toggle = snapMenu->addAction(QStringLiteral("Snap every move"));
        toggle->setCheckable(true);
        toggle->setChecked(state_.snap);
        QObject::connect(toggle, &QAction::triggered, this, [this](bool on)
        { if (onSnap) onSnap(on); });
        if (fillSnapMenu)
        {
            snapMenu->addSeparator();
            fillSnapMenu(snapMenu);
        }
    });
    // A choice in the menu (a new step, say) shows on the button at once.
    // The chosen action runs just after the menu hides, so wait a turn.
    QObject::connect(snapMenu, &QMenu::aboutToHide, this, [this]
    {
        QTimer::singleShot(0, this, [this] { if (onSnap) onSnap(state_.snap); });
    });
    snap_->setMenu(snapMenu);
    snap_->setPopupMode(QToolButton::MenuButtonPopup);
    QObject::connect(snap_, &QToolButton::clicked, this, [this]
    { if (onSnap) onSnap(!state_.snap); });
    row->addWidget(snap_);

    importModel_ = MakeButton(this, "SagaSceneImportModel", tr("Import 3D"), {});
    Icon(importModel_, EditorIcon::Import);
    QObject::connect(importModel_, &QToolButton::clicked, this, [this]
    { if (onImportModel) onImportModel(); });
    row->addWidget(importModel_);

    row->addStretch(1);

    view_ = MakeButton(this, "SagaSceneView", QStringLiteral("Perspective  \u25BE"),
                       QStringLiteral("Look at the scene in perspective or from one side"));
    auto* viewMenu = new QMenu(view_);
    for (const ViewportMode view : {ViewportMode::Perspective, ViewportMode::Top,
                                    ViewportMode::Front, ViewportMode::Right})
    {
        QAction* choice = viewMenu->addAction(ViewName(view));
        choice->setCheckable(true);
        QObject::connect(choice, &QAction::triggered, this, [this, view]
        { if (onView) onView(view); });
    }
    QObject::connect(viewMenu, &QMenu::aboutToShow, this, [this, viewMenu]
    {
        for (QAction* choice : viewMenu->actions())
            choice->setChecked(choice->text() == ViewName(state_.view));
    });
    Dropdown(view_, viewMenu);
    row->addWidget(view_);

    Show(state_);
}

void SceneToolbar::Show(const SceneToolbarState& state)
{
    state_ = state;
    const auto index = static_cast<int>(state.tool);
    for (int at = 0; at < kTools; ++at)
    {
        tools_[at]->setChecked(at == index);
        tools_[at]->setEnabled(state.hasScene);
    }
    // Tiles are painted on a 2D scene's plane.
    for (const auto tool : {SceneToolbarState::Tool::Paint, SceneToolbarState::Tool::Erase})
        tools_[static_cast<int>(tool)]->setVisible(state.twoDimensional);
    tools_[static_cast<int>(SceneToolbarState::Tool::Paint)]->setToolTip(
        QStringLiteral("Paint %1 tiles: click or drag on the scene. The arrow picks another tile. "
                       "Esc goes back to Select.").arg(QString::fromStdString(state.brushTileName)));
    objects_->setEnabled(state.hasScene);
    // A 3D scene imports models; a 2D scene imports pictures as sprites.
    importModel_->setEnabled(state.hasScene && !state.importingModel);
    importModel_->setText(state.importingModel ? tr("Importing...")
                          : state.twoDimensional ? tr("Import sprite") : tr("Import 3D"));
    importModel_->setToolTip(state.twoDimensional
        ? tr("Choose a PNG picture or drop it on the scene to add a sprite.")
        : tr("Choose a model or archive to import at the centre of the view, or drop it on the scene."));
    dimension_->setEnabled(state.hasScene);
    dimension_->setText((state.twoDimensional ? QStringLiteral("2D") : QStringLiteral("3D")) +
                        QStringLiteral("  \u25BE"));
    snap_->setChecked(state.snap);
    snap_->setEnabled(state.hasScene);
    snap_->setText(state.snap ? QStringLiteral("Snap ") + StepText(state.snapStep)
                              : QStringLiteral("Snap"));
    snap_->setToolTip(state.snap
        ? QStringLiteral("Every move snaps in %1 steps. Click to turn it off.").arg(StepText(state.snapStep))
        : QStringLiteral("Snap every move to the step. Holding Ctrl while you drag snaps once."));
    // A 2D scene is always seen flat from the front.
    view_->setEnabled(state.hasScene && !state.twoDimensional);
    view_->setText((state.twoDimensional ? QStringLiteral("Flat view") : ViewName(state.view)) +
                   (state.twoDimensional ? QString() : QStringLiteral("  \u25BE")));
}

void SceneToolbar::BuildObjectsMenu()
{
    QMenu* menu = objects_->menu();
    menu->clear();
    const auto list = listObjects ? listObjects() : std::vector<SceneToolbarObject>{};
    if (list.empty())
    {
        menu->addAction(QStringLiteral("No objects yet. Add one from the Kit."))->setEnabled(false);
        return;
    }
    for (const SceneToolbarObject& object : list)
    {
        const QString indent(object.depth * 4, QLatin1Char(' '));
        QAction* action = menu->addAction(indent + QString::fromStdString(
            object.name.empty() ? object.id : object.name));
        QObject::connect(action, &QAction::triggered, this, [this, id = object.id]
        { if (onObject) onObject(id); });
    }
}

} // namespace SagaEditor
