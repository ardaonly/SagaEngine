// SPDX-License-Identifier: MPL-2.0
/// @file QtUIMainWindowLayout.cpp
/// @brief The main window: laying out the shell and the Studio, and docking,
///        focusing, showing and saving the panels.

#include "SagaEditorQt/QtUIMainWindow.h"
#include "SagaEditorQt/QtUIMainWindowImpl.h"
#include "Panels/GameExportDialog.h"
#include "SagaEditor/Shell/ShellLayout.h"
#include "SagaEditorQt/EditorIcons.h"
#include "SagaEditorQt/EditorStyle.h"

#include <QDesktopServices>
#include <QMainWindow>
#include <QButtonGroup>
#include <QFrame>
#include <QMessageBox>
#include <QPointer>
#include <QUrl>
#include <QDockWidget>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QInputDialog>
#include <QLineEdit>
#include <QLabel>
#include <QToolButton>
#include <QTabBar>
#include <QMenuBar>
#include <QMenu>
#include <QAction>
#include <QStatusBar>
#include <QStatusTipEvent>
#include <QToolBar>
#include <QTimer>
#include <QKeySequence>
#include <QVariant>
#include <QPainter>
#include <QPalette>
#include <QStyle>
#include <QPixmap>
#include <QPolygonF>
#include <QCoreApplication>
#include <QEvent>
#include <QStackedWidget>
#include <QWidget>
#include <QString>
#include <QCloseEvent>
#include <QScreen>
#include <QObject>
#include <algorithm>
#include <functional>
#include <optional>
#include <utility>
#include <unordered_map>
#include <string>
namespace SagaEditor
{
using namespace QtUIMainWindowDetail;

namespace
{
struct ToolbarIcon
{
    EditorIcon icon;
    EditorIconColor color = EditorIconColor::Mono;
};

/// Saga 16 icon for a toolbar command; commands without one show text only.
std::optional<ToolbarIcon> ToolbarIconFor(const std::string& commandId)
{
    static const std::unordered_map<std::string, ToolbarIcon> icons = {
        {"saga.command.world.play", {EditorIcon::Play}},
        {"saga.command.world.stop", {EditorIcon::Stop}},
        {"saga.command.file.save", {EditorIcon::Save}},
        {"saga.command.edit.undo", {EditorIcon::Undo}},
        {"saga.command.edit.redo", {EditorIcon::Redo}},
        {"saga.command.view.code_box", {EditorIcon::ScriptCSharp}},
        {"saga.command.view.problems", {EditorIcon::Warning, EditorIconColor::Category}},
        {"saga.command.view.packages", {EditorIcon::Package}},
        {"saga.command.editor.customize", {EditorIcon::Settings}},
    };
    const auto it = icons.find(commandId);
    if (it == icons.end())
        return std::nullopt;
    return it->second;
}

/// The one primary button of the editor: running the game.
constexpr const char* kPrimaryToolbarCommand = "saga.command.world.play";
constexpr const char* kRestartCommand = "saga.command.world.restart";

/// The header's settings button, the last command on the right.
constexpr const char* kCustomizeEditorCommand = "saga.command.editor.customize";

/// Commands that act on the whole project; the project button lists them.
bool IsProjectCommand(const std::string& commandId)
{
    return commandId == "saga.command.file.new_project" ||
           commandId == "saga.command.file.open_project" ||
           commandId == "saga.command.file.close_project" ||
           commandId == "saga.command.file.project_settings" ||
           commandId == "saga.command.file.export_game";
}

/// A small down chevron in the given color, for the arrow beside Play.
QIcon ChevronIcon(const QColor& color)
{
    QIcon icon;
    for (const qreal ratio : {1.0, 2.0})
    {
        QPixmap pixmap(QSize(10, 10) * ratio);
        pixmap.setDevicePixelRatio(ratio);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing, true);
        QPen pen(color, 1.6);
        pen.setCapStyle(Qt::SquareCap);
        pen.setJoinStyle(Qt::MiterJoin);
        painter.setPen(pen);
        painter.drawPolyline(QPolygonF({QPointF(2, 3.5), QPointF(5, 6.5), QPointF(8, 3.5)}));
        painter.end();
        icon.addPixmap(pixmap);
    }
    return icon;
}

/// Calls back whenever the theme changes, so drawn pictures follow it.
class PaletteWatcher final : public QObject
{
public:
    PaletteWatcher(QWidget* watched, std::function<void()> onChange)
        : QObject(watched), onChange_(std::move(onChange))
    {
        watched->installEventFilter(this);
        onChange_();
    }

    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (event->type() == QEvent::ApplicationPaletteChange ||
            event->type() == QEvent::PaletteChange)
            onChange_();
        return QObject::eventFilter(watched, event);
    }

private:
    std::function<void()> onChange_;
};

Qt::DockWidgetArea StudioDockArea(const std::string& area)
{
    if (area == "left") return Qt::LeftDockWidgetArea;
    if (area == "right" || area == "right_below") return Qt::RightDockWidgetArea;
    return Qt::BottomDockWidgetArea;
}

} // namespace

// ─── Chrome ───────────────────────────────────────────────────────────────────

void QtUIMainWindow::ApplyShellLayout(const ShellLayout& layout)
{
    Impl& impl = *m_impl;
    // A toolbar retired with deleteLater can still receive input this turn.
    delete impl.commandContext;
    impl.commandContext = new QObject(impl.editorContext);
    impl.commandActions.clear();
    impl.projectButton = nullptr;
    impl.saveButton = nullptr;
    impl.playOptionsButton = nullptr;
    impl.headerRightMarker = nullptr;
    impl.playAction = nullptr;
    impl.RetireToolbar(impl.mainToolbar);

    // With toolbar commands the editor gets one header row, as in the design:
    // the brand, the project, the menus and the commands.
    // Without them the menus keep the window's own menu bar.
    const bool header = !layout.mainToolbarItems.empty();
    QMenuBar* windowBar = impl.window->menuBar();
    windowBar->clear();
    windowBar->setVisible(layout.showMenuBar && !header);
    impl.hidWindowMenuBar = header;
    impl.window->statusBar()->setVisible(layout.showStatusBar);

    if (!header)
    {
        for (const MenuDescriptor& menuDesc : layout.menus)
        {
            auto* menu = windowBar->addMenu(QString::fromStdString(menuDesc.title));
            QObject::connect(impl.commandContext, &QObject::destroyed, menu, &QObject::deleteLater);
            impl.FillMenu(menu, menuDesc.items);
        }
        return;
    }

    auto* bar = new QToolBar(QStringLiteral("Workspace"), impl.window);
    impl.mainToolbar = bar;
    bar->setObjectName(QStringLiteral("SagaEditorWorkspaceToolbar"));
    bar->setMovable(false);
    bar->setFloatable(false);
    bar->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    bar->setIconSize(QSize(16, 16));
    bar->setVisible(layout.showMainToolbar);

    // ── Brand ────────────────────────────────────────────────────────────────
    auto* brand = new QWidget(bar);
    brand->setObjectName(QStringLiteral("SagaHeaderBrand"));
    auto* brandRow = new QHBoxLayout(brand);
    brandRow->setContentsMargins(6, 0, 10, 0);
    brandRow->setSpacing(8);
    auto* logo = new QLabel(brand);
    logo->setObjectName(QStringLiteral("SagaHeaderLogo"));
    logo->setFixedSize(22, 22);
    new PaletteWatcher(logo, [logo] { logo->setPixmap(MakeSagaLogo(IsDarkTheme(), 22)); });
    auto* name = new QLabel(QStringLiteral("Saga"), brand);
    SetStyleRole(name, "brand");
    brandRow->addWidget(logo);
    brandRow->addWidget(name);
    bar->addWidget(brand);
    bar->addSeparator();

    // ── Project ──────────────────────────────────────────────────────────────
    const MenuDescriptor* playMenu = nullptr;
    const MenuDescriptor* layoutMenu = nullptr;
    std::vector<MenuItemDescriptor> projectItems;
    for (const MenuDescriptor& menuDesc : layout.menus)
    {
        if (menuDesc.title == "Play") playMenu = &menuDesc;
        if (menuDesc.title == "Layout") layoutMenu = &menuDesc;
        if (menuDesc.title == "File")
            for (const MenuItemDescriptor& item : menuDesc.items)
                if (IsProjectCommand(item.commandId))
                    projectItems.push_back(item);
    }
    auto* project = new QToolButton(bar);
    project->setObjectName(QStringLiteral("SagaProjectButton"));
    project->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    SetButtonKind(project, "project");
    if (!projectItems.empty())
    {
        auto* menu = new QMenu(project);
        impl.FillMenu(menu, projectItems);
        project->setMenu(menu);
        project->setPopupMode(QToolButton::InstantPopup);
        QToolButton* button = project;
        new PaletteWatcher(project, [button]
        {
            button->setIcon(ChevronIcon(button->palette().color(QPalette::WindowText)));
        });
        project->setLayoutDirection(Qt::RightToLeft); // the arrow after the name
    }
    impl.projectButton = project;
    impl.ShowProjectName();
    QObject::connect(impl.window, &QWidget::windowTitleChanged, impl.commandContext,
                     [m = m_impl.get()] { m->ShowProjectName(); });
    bar->addWidget(project);

    // ── Menus ────────────────────────────────────────────────────────────────
    // Play's choices sit under the arrow beside Play, so the Play and Layout
    // menus leave the row; Layout's workspace commands move to the end of
    // View.
    if (layout.showMenuBar)
    {
        // A menu bar stretches to the row's height; a box keeps it centered.
        auto* menuBox = new QWidget(bar);
        auto* menuColumn = new QVBoxLayout(menuBox);
        menuColumn->setContentsMargins(0, 0, 0, 0);
        auto* menus = new QMenuBar(menuBox);
        menuColumn->addWidget(menus, 0, Qt::AlignVCenter);
        menus->setObjectName(QStringLiteral("SagaHeaderMenus"));
        menus->setNativeMenuBar(false);
        bool layoutPlaced = false;
        for (const MenuDescriptor& menuDesc : layout.menus)
        {
            if (&menuDesc == playMenu || &menuDesc == layoutMenu)
                continue;
            QMenu* menu = menus->addMenu(QString::fromStdString(menuDesc.title));
            impl.FillMenu(menu, menuDesc.items);
            if (menuDesc.title == "View" && layoutMenu)
            {
                menu->addSeparator();
                impl.FillMenu(menu->addMenu(QStringLiteral("Layout")), layoutMenu->items);
                layoutPlaced = true;
            }
        }
        if (layoutMenu && !layoutPlaced)
            impl.FillMenu(menus->addMenu(QString::fromStdString(layoutMenu->title)),
                          layoutMenu->items);
        bar->addWidget(menuBox);
    }

    // Where the commands start, after the menus.
    auto* marker = new QWidget(bar);
    marker->setFixedWidth(0);
    impl.headerRightMarker = bar->addWidget(marker);

    // ── Commands, in the design's order ──────────────────────────────────────
    std::vector<MenuItemDescriptor> others;
    const MenuItemDescriptor* play = nullptr;
    const MenuItemDescriptor* save = nullptr;
    const MenuItemDescriptor* undo = nullptr;
    const MenuItemDescriptor* redo = nullptr;
    const MenuItemDescriptor* customize = nullptr;
    for (const MenuItemDescriptor& item : layout.mainToolbarItems)
    {
        if (item.separator) continue;
        if (item.commandId == kPrimaryToolbarCommand) play = &item;
        else if (item.commandId == "saga.command.file.save") save = &item;
        else if (item.commandId == "saga.command.edit.undo") undo = &item;
        else if (item.commandId == "saga.command.edit.redo") redo = &item;
        else if (item.commandId == kCustomizeEditorCommand) customize = &item;
        // Play turns into Stop while the game runs, so Stop needs no button.
        else if (item.commandId == "saga.command.world.stop" &&
                 std::any_of(layout.mainToolbarItems.begin(), layout.mainToolbarItems.end(),
                     [](const MenuItemDescriptor& other)
                     { return other.commandId == kPrimaryToolbarCommand; }))
            continue;
        else others.push_back(item);
    }

    const auto addIconCommand = [&impl, bar](const MenuItemDescriptor& item)
    {
        QAction* action = bar->addAction(QString::fromStdString(item.label));
        if (!item.commandId.empty())
            impl.BindCommand(action, item.commandId);
        if (const std::optional<ToolbarIcon> icon = ToolbarIconFor(item.commandId))
        {
            BindThemedIcon(bar, [action](const QIcon& drawn) { action->setIcon(drawn); },
                           icon->icon, EditorIconSurface::Theme, icon->color);
            // The icon says it; the tooltip names it.
            action->setToolTip(QString::fromStdString(item.label));
            if (auto* button = qobject_cast<QToolButton*>(bar->widgetForAction(action)))
                button->setToolButtonStyle(Qt::ToolButtonIconOnly);
        }
        return action;
    };

    if (save)
    {
        // Saved is a state first: it reads "Saved", and turns into a Save
        // button only while something waits to be saved.
        QAction* saveAction = new QAction(QString::fromStdString(save->label), bar);
        impl.BindCommand(saveAction, save->commandId);
        auto* button = new QToolButton(bar);
        button->setObjectName(QStringLiteral("SagaSaveState"));
        button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        SetButtonKind(button, "saveState");
        BindThemedIcon(button, [button](const QIcon& drawn) { button->setIcon(drawn); },
                       EditorIcon::Save, EditorIconSurface::Theme, EditorIconColor::Mono);
        QObject::connect(button, &QToolButton::clicked, impl.commandContext,
                         [m = m_impl.get(), saveAction]
        {
            if (m->saveDirty)
                saveAction->trigger();
        });
        impl.saveButton = button;
        impl.ShowSaveState();
        bar->addWidget(button);
        if (undo || redo)
            bar->addSeparator();
    }
    if (undo) addIconCommand(*undo);
    if (redo) addIconCommand(*redo);
    for (const MenuItemDescriptor& item : others) addIconCommand(item);

    if (play)
    {
        // While the game runs, Restart beside Stop starts it over.
        QAction* restart = bar->addAction(QStringLiteral("Restart"));
        impl.BindCommand(restart, kRestartCommand);
        restart->setToolTip(QStringLiteral("Stop the game and start it again"));
        if (auto* button = qobject_cast<QToolButton*>(bar->widgetForAction(restart)))
        {
            button->setObjectName(QStringLiteral("SagaRestartButton"));
            button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        }
        BindThemedIcon(bar, [restart](const QIcon& drawn) { restart->setIcon(drawn); },
                       EditorIcon::Redo, EditorIconSurface::Theme, EditorIconColor::Mono);
        restart->setVisible(false);
        impl.restartAction = restart;

        QAction* action = bar->addAction(QString::fromStdString(play->label));
        impl.BindCommand(action, play->commandId);
        // The Play menu's shortcut (F5) stays on the one Play button, which
        // also stops the game.
        std::string playShortcut = play->shortcut;
        if (playShortcut.empty() && playMenu)
            for (const MenuItemDescriptor& item : playMenu->items)
                if (item.commandId == kPrimaryToolbarCommand && !item.shortcut.empty())
                    playShortcut = item.shortcut;
        if (!playShortcut.empty())
            action->setShortcut(QKeySequence(QString::fromStdString(playShortcut)));
        if (auto* button = qobject_cast<QToolButton*>(bar->widgetForAction(action)))
        {
            button->setObjectName(QStringLiteral("SagaPlayButton"));
            SetButtonKind(button, "primary");
        }
        impl.playAction = action;
        QObject::connect(action, &QObject::destroyed, impl.commandContext,
            [m = m_impl.get(), action] { if (m->playAction == action) m->playAction = nullptr; });
        Impl* owner = m_impl.get();
        const QPointer<QObject> context(impl.commandContext);
        BindThemedIcon(bar,
            [owner, context](const QIcon& drawn)
            {
                if (!context)
                    return;
                owner->playIcon = drawn;
                owner->ShowPlayState();
            },
            EditorIcon::Play, EditorIconSurface::Inverse, EditorIconColor::Mono);
        BindThemedIcon(bar,
            [owner, context](const QIcon& drawn)
            {
                if (!context)
                    return;
                owner->stopIcon = drawn;
                owner->ShowPlayState();
            },
            EditorIcon::Stop, EditorIconSurface::Inverse, EditorIconColor::Mono);

        // The arrow beside Play holds the other ways to play.
        std::vector<MenuItemDescriptor> choices;
        if (playMenu)
            for (const MenuItemDescriptor& item : playMenu->items)
                if (item.commandId != kPrimaryToolbarCommand &&
                    !(item.separator && (choices.empty() || choices.back().separator)))
                    choices.push_back(item);
        while (!choices.empty() && choices.back().separator)
            choices.pop_back();
        if (!choices.empty())
        {
            auto* options = new QToolButton(bar);
            options->setObjectName(QStringLiteral("SagaPlayOptions"));
            options->setToolTip(QStringLiteral("Other ways to play"));
            options->setPopupMode(QToolButton::InstantPopup);
            SetButtonKind(options, "primaryArrow");
            auto* menu = new QMenu(options);
            impl.FillMenu(menu, choices);
            options->setMenu(menu);
            new PaletteWatcher(options, [options]
            {
                const QColor arrow = IsDarkTheme() ? QColor(QStringLiteral("#111111"))
                                                   : QColor(QStringLiteral("#FFFFFF"));
                options->setIcon(ChevronIcon(arrow));
            });
            impl.playOptionsButton = options;
            bar->addWidget(options);
        }
    }
    if (impl.onFeedback)
    {
        auto* spacer = new QWidget(bar);
        spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        bar->addWidget(spacer);
        auto* feedback = bar->addAction(QStringLiteral("Feedback"));
        feedback->setObjectName(QStringLiteral("SagaEditorFeedback"));
        QObject::connect(feedback, &QAction::triggered, impl.commandContext, impl.onFeedback);
    }
    if (customize)
        addIconCommand(*customize);

    impl.window->addToolBar(Qt::TopToolBarArea, bar);
    impl.ShowPlayState();
}

void QtUIMainWindow::ResetWorkspaceLayout()
{
    const auto place = [this](const char* id, Qt::DockWidgetArea area)
    {
        const auto it = m_impl->dockMap.find(id);
        if (it == m_impl->dockMap.end())
            return;
        it->second->setFloating(false);
        m_impl->window->addDockWidget(area, it->second);
    };
    place("saga.panel.hierarchy", Qt::LeftDockWidgetArea);
    place("saga.panel.inspector", Qt::RightDockWidgetArea);
    place("saga.panel.assetbrowser", Qt::BottomDockWidgetArea);
    place("saga.panel.code_box", Qt::BottomDockWidgetArea);
    place("saga.panel.problems", Qt::BottomDockWidgetArea);
    const auto sources = m_impl->dockMap.find("saga.panel.assetbrowser");
    const auto codeBox = m_impl->dockMap.find("saga.panel.code_box");
    const auto problems = m_impl->dockMap.find("saga.panel.problems");
    if (sources != m_impl->dockMap.end() && codeBox != m_impl->dockMap.end())
        m_impl->window->tabifyDockWidget(codeBox->second, sources->second);
    if (codeBox != m_impl->dockMap.end() && problems != m_impl->dockMap.end())
        m_impl->window->tabifyDockWidget(codeBox->second, problems->second);
}

void QtUIMainWindow::ApplyStudioLayout(const StudioDockLayout& layout)
{
    if (layout.groups.empty())
    {
        ResetWorkspaceLayout();
        return;
    }
    QMainWindow* window = m_impl->window;
    // The side panels run the full height, so the panels under the scene are
    // as wide as the scene and no wider.
    window->setCorner(Qt::BottomLeftCorner, Qt::LeftDockWidgetArea);
    window->setCorner(Qt::BottomRightCorner, Qt::RightDockWidgetArea);

    const auto dockFor = [this](const std::string& panelId) -> QDockWidget*
    {
        const auto it = m_impl->dockMap.find(panelId);
        return it == m_impl->dockMap.end() ? nullptr : it->second;
    };

    QList<QPointer<QDockWidget>> horizontalDocks;
    QList<int> horizontalSizes;
    QList<QPointer<QDockWidget>> verticalDocks;
    QList<int> verticalSizes;
    QList<QPointer<QDockWidget>> firstTabs;
    QDockWidget* bottomFirst = nullptr;
    QDockWidget* rightFirst = nullptr;

    // The group under the scene is placed before the strip below it, and the
    // right column before the panels stacked under it.
    std::vector<const StudioDockGroup*> ordered;
    for (const char* area : {"left", "right", "right_below", "bottom", "bottom_strip"})
        for (const StudioDockGroup& group : layout.groups)
            if (group.area == area)
                ordered.push_back(&group);

    for (const StudioDockGroup* group : ordered)
    {
        QDockWidget* first = nullptr;
        for (const std::string& panelId : group->panels)
        {
            QDockWidget* dock = dockFor(panelId);
            if (!dock)
                continue;
            dock->setFloating(false);
            if (!first)
            {
                if (group->area == "bottom_strip" && bottomFirst)
                {
                    window->addDockWidget(Qt::BottomDockWidgetArea, dock);
                    window->splitDockWidget(bottomFirst, dock, Qt::Vertical);
                }
                else if (group->area == "right_below" && rightFirst)
                {
                    window->addDockWidget(Qt::RightDockWidgetArea, dock);
                    window->splitDockWidget(rightFirst, dock, Qt::Vertical);
                }
                else
                {
                    window->addDockWidget(StudioDockArea(group->area), dock);
                }
                first = dock;
                continue;
            }
            window->addDockWidget(StudioDockArea(group->area), dock);
            window->tabifyDockWidget(first, dock);
        }
        if (!first)
            continue;
        if (group->area == "bottom")
            bottomFirst = first;
        if (group->area == "right")
            rightFirst = first;
        firstTabs.push_back(first);
        if (group->size <= 0)
            continue;
        if (group->area == "left" || group->area == "right")
        {
            horizontalDocks.push_back(first);
            horizontalSizes.push_back(group->size);
        }
        else
        {
            verticalDocks.push_back(first);
            verticalSizes.push_back(group->size);
        }
    }

    // Wide tool pages open beside the editor in their own window. A window
    // the user has already moved stays where it is.
    for (const std::string& panelId : layout.ownWindowPanels)
    {
        QDockWidget* dock = dockFor(panelId);
        if (!dock || dock->isFloating())
            continue;
        dock->setFloating(true);
        const QSize size = QSize(820, 560).expandedTo(dock->minimumSizeHint())
                                          .boundedTo(window->size());
        dock->resize(size);
        dock->move(window->mapToGlobal(window->rect().center()) -
                   QPoint(size.width() / 2, size.height() / 2));
    }

    // Visibility is applied after the layout, so sizes and open tabs are set
    // once Saga Studio's panels are shown.
    QTimer::singleShot(0, m_impl->editorContext,
        [window, horizontalDocks, horizontalSizes, verticalDocks, verticalSizes, firstTabs]
        {
            // Shown panels settle their own minimum sizes first, so a Code
            // Box that now opens on C# can be given its zone's height.
            QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
            const auto shown = [](const QList<QPointer<QDockWidget>>& docks,
                                  const QList<int>& sizes,
                                  QList<QDockWidget*>& outDocks, QList<int>& outSizes)
            {
                for (qsizetype index = 0; index < docks.size(); ++index)
                    if (docks[index] && docks[index]->isVisible())
                    {
                        outDocks.push_back(docks[index].data());
                        outSizes.push_back(sizes[index]);
                    }
            };
            QList<QDockWidget*> docks;
            QList<int> sizes;
            shown(horizontalDocks, horizontalSizes, docks, sizes);
            if (!docks.isEmpty())
                window->resizeDocks(docks, sizes, Qt::Horizontal);
            docks.clear();
            sizes.clear();
            shown(verticalDocks, verticalSizes, docks, sizes);
            if (!docks.isEmpty())
                window->resizeDocks(docks, sizes, Qt::Vertical);
            for (const QPointer<QDockWidget>& dock : firstTabs)
                if (dock && dock->isVisible())
                    dock->raise();
        });
    m_impl->ScheduleDockChrome();
}

// ─── Panel Docking ────────────────────────────────────────────────────────────

void QtUIMainWindow::DockPanel(QWidget*           widget,
                                const std::string& panelId,
                                const std::string& title,
                                UIDockArea         area)
{
    if (area == UIDockArea::Center)
    {
        if (m_impl->centralStack)
        {
            m_impl->centralStack->addWidget(widget);
            m_impl->centralStack->setCurrentWidget(widget);
        }
        else
            m_impl->window->setCentralWidget(widget);
        m_impl->centralWidget = widget;
        m_impl->centralPanelId = panelId;
        m_impl->widgetMap[panelId] = widget;
        return;
    }

    auto* dock = new QDockWidget(QString::fromStdString(title), m_impl->window);
    dock->setObjectName(QString::fromStdString(panelId));
    dock->setTitleBarWidget(new DockTitleBar(dock));
    dock->setWidget(widget);

    if (area == UIDockArea::Floating)
    {
        dock->setFloating(true);
        dock->show();
    }
    else
    {
        m_impl->window->addDockWidget(Impl::ToDockArea(area), dock);
    }

    QObject::connect(dock, &QDockWidget::visibilityChanged, m_impl->editorContext,
                     [this](bool) { m_impl->ScheduleDockChrome(); });
    QObject::connect(dock, &QDockWidget::topLevelChanged, m_impl->editorContext,
                     [this](bool) { m_impl->ScheduleDockChrome(); });
    QObject::connect(dock, &QDockWidget::dockLocationChanged, m_impl->editorContext,
                     [this](Qt::DockWidgetArea) { m_impl->ScheduleDockChrome(); });

    m_impl->dockMap[panelId] = dock;
    m_impl->widgetMap[panelId] = widget;
}

void QtUIMainWindow::UndockPanel(const std::string& panelId)
{
    auto it = m_impl->dockMap.find(panelId);
    if (it == m_impl->dockMap.end())
    {
        if (panelId == m_impl->centralPanelId)
        {
            if (m_impl->centralStack)
            {
                m_impl->centralStack->removeWidget(m_impl->centralWidget);
                delete m_impl->centralWidget;
            }
            else
                delete m_impl->window->takeCentralWidget();
            m_impl->centralWidget = nullptr;
            m_impl->centralPanelId.clear();
            m_impl->widgetMap.erase(panelId);
        }
        return;
    }

    m_impl->window->removeDockWidget(it->second);
    it->second->deleteLater();
    m_impl->dockMap.erase(it);
    m_impl->widgetMap.erase(panelId);
}

void QtUIMainWindow::FocusPanel(const std::string& panelId)
{
    auto it = m_impl->dockMap.find(panelId);
    if (it != m_impl->dockMap.end())
    {
        it->second->show();
        it->second->raise();
        return;
    }

    auto widgetIt = m_impl->widgetMap.find(panelId);
    if (widgetIt != m_impl->widgetMap.end())
    {
        widgetIt->second->show();
        widgetIt->second->setFocus();
    }
}

void QtUIMainWindow::SetPanelVisible(const std::string& panelId, bool visible)
{
    auto dockIt = m_impl->dockMap.find(panelId);
    if (dockIt != m_impl->dockMap.end())
    {
        dockIt->second->setVisible(visible);
        return;
    }

    auto widgetIt = m_impl->widgetMap.find(panelId);
    if (widgetIt != m_impl->widgetMap.end())
    {
        widgetIt->second->setVisible(visible);
    }
}

// ─── Layout Persistence ───────────────────────────────────────────────────────

std::vector<uint8_t> QtUIMainWindow::SaveState() const
{
    const QByteArray raw = m_impl->window->saveState();
    return std::vector<uint8_t>(raw.begin(), raw.end());
}

bool QtUIMainWindow::RestoreState(const std::vector<uint8_t>& state)
{
    const QByteArray raw(reinterpret_cast<const char*>(state.data()),
                         static_cast<qsizetype>(state.size()));
    if (!m_impl->window->restoreState(raw)) return false;
    const auto screens = QGuiApplication::screens();
    QScreen* fallback = QGuiApplication::primaryScreen();
    if (!fallback || screens.empty()) return false;
    for (const auto& [id, dock] : m_impl->dockMap)
    {
        (void)id;
        if (!dock->isFloating()) continue;
        const QRect geometry = dock->frameGeometry();
        const bool reachable = std::any_of(screens.begin(), screens.end(),
            [&geometry](const QScreen* screen)
            { return screen->availableGeometry().intersects(geometry); });
        if (reachable) continue;
        const QRect available = fallback->availableGeometry();
        const QSize size = geometry.size().boundedTo(available.size());
        dock->setGeometry(QRect(available.topLeft(), size));
    }
    return true;
}

} // namespace SagaEditor
