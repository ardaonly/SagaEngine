// SPDX-License-Identifier: MPL-2.0
/// @file QtUIMainWindow.cpp
/// @brief Qt implementation of IUIMainWindow.

#include "SagaEditorQt/QtUIMainWindow.h"
#include "SagaEditor/Shell/ShellLayout.h"
#include "SagaEditorQt/EditorIcons.h"
#include "SagaEditorQt/EditorStyle.h"
#include "SagaEditorQt/WorkModeWidgets.h"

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
#include <QInputDialog>
#include <QLineEdit>
#include <QLabel>
#include <QToolButton>
#include <QTabBar>
#include <QMenuBar>
#include <QMenu>
#include <QAction>
#include <QStatusBar>
#include <QToolBar>
#include <QTimer>
#include <QCoreApplication>
#include <QEvent>
#include <QStackedWidget>
#include <QWidget>
#include <QString>
#include <QCloseEvent>
#include <QScreen>
#include <QObject>
#include <algorithm>
#include <optional>
#include <utility>
#include <unordered_map>
#include <string>

namespace SagaEditor
{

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

/// The work mode switcher sits just before this toolbar command.
constexpr const char* kCustomizeEditorCommand = "saga.command.editor.customize";

constexpr int kToastMilliseconds = 4000;

Qt::DockWidgetArea WorkModeDockArea(const std::string& area)
{
    if (area == "left") return Qt::LeftDockWidgetArea;
    if (area == "right") return Qt::RightDockWidgetArea;
    return Qt::BottomDockWidgetArea;
}

/// Panel title bar in the Swiss style: an upper-case kicker and a close
/// button. Mouse presses fall through to the dock, so dragging and
/// double-click-to-float keep working.
class DockTitleBar final : public QWidget
{
public:
    explicit DockTitleBar(QDockWidget* dock)
        : QWidget(dock)
    {
        setObjectName(QStringLiteral("SagaDockTitleBar"));
        setAttribute(Qt::WA_StyledBackground, true);
        SetStyleRole(this, "dockTitle");

        auto* row = new QHBoxLayout(this);
        row->setContentsMargins(10, 4, 4, 4);
        row->setSpacing(2);

        title_ = new QLabel(this);
        title_->setObjectName(QStringLiteral("SagaDockTitle"));
        row->addWidget(title_, 1);

        close_ = new QToolButton(this);
        close_->setObjectName(QStringLiteral("SagaDockClose"));
        close_->setToolTip(QStringLiteral("Close panel"));
        close_->setAutoRaise(true);
        close_->setFocusPolicy(Qt::NoFocus);
        BindThemedIcon(close_, [button = close_](const QIcon& icon) { button->setIcon(icon); },
                       EditorIcon::Close, EditorIconSurface::Theme, EditorIconColor::Mono, 12);
        row->addWidget(close_);

        QObject::connect(close_, &QToolButton::clicked, dock, &QDockWidget::close);
        QObject::connect(dock, &QDockWidget::windowTitleChanged, this,
                         [this](const QString& title) { SetTitle(title); });
        QObject::connect(dock, &QDockWidget::featuresChanged, this,
                         [this](QDockWidget::DockWidgetFeatures features) { SetFeatures(features); });
        SetTitle(dock->windowTitle());
        SetFeatures(dock->features());
    }

    /// A panel that shares its zone with others is named by its tab, so the
    /// bar folds away instead of naming it a second time.
    void SetCollapsed(bool collapsed)
    {
        if (collapsed_ == collapsed)
            return;
        collapsed_ = collapsed;
        title_->setVisible(!collapsed);
        close_->setVisible(!collapsed && closable_);
        updateGeometry();
    }

    [[nodiscard]] QSize sizeHint() const override
    {
        return collapsed_ ? QSize(0, 0) : QWidget::sizeHint();
    }
    [[nodiscard]] QSize minimumSizeHint() const override
    {
        return collapsed_ ? QSize(0, 0) : QWidget::minimumSizeHint();
    }

private:
    void SetTitle(const QString& title)
    {
        title_->setText(title);
        ApplyKickerStyle(title_);
    }

    void SetFeatures(QDockWidget::DockWidgetFeatures features)
    {
        closable_ = features.testFlag(QDockWidget::DockWidgetClosable);
        close_->setVisible(closable_ && !collapsed_);
    }

    QLabel* title_ = nullptr;
    QToolButton* close_ = nullptr;
    bool closable_ = true;
    bool collapsed_ = false;
};
} // namespace

// ─── Inner QMainWindow subclass ───────────────────────────────────────────────

/// Private QMainWindow subclass — forwards closeEvent to the registered callback.
class QtMainWindowWidget : public QMainWindow
{
public:
    explicit QtMainWindowWidget(QWidget* parent = nullptr)
        : QMainWindow(parent)
    {
        setAnimated(false);
    }

    IUIMainWindow::CloseCallback onClose; ///< Forwarded from IUIMainWindow::SetOnClose.

protected:
    void closeEvent(QCloseEvent* event) override
    {
        if (!onClose || onClose()) event->accept();
        else event->ignore();
    }
};

// ─── Pimpl ────────────────────────────────────────────────────────────────────

struct QtUIMainWindow::Impl
{
    static constexpr const char* kWorkflowStateTimerObjectName =
        "SagaEditorWorkflowStateTimer";

    QMainWindow* window = nullptr;
    QStackedWidget* centralStack = nullptr;
    bool ownsWindow = true;
    QWidget* centralWidget = nullptr;
    std::string centralPanelId;

    /// panelId → QDockWidget* (non-owning; Qt parent is the main window).
    std::unordered_map<std::string, QDockWidget*> dockMap;
    std::unordered_map<std::string, QWidget*>     widgetMap;
    CommandCallback                               onCommand;
    WorkflowStateCallback                         onWorkflowStatePoll;
    QToolBar*                                     mainToolbar = nullptr;
    QToolBar*                                     modeToolbar = nullptr;
    QTimer*                                       workflowStateTimer = nullptr;
    std::vector<EditorWorkMode>                   workModes;
    std::string                                   activeWorkMode;
    /// The switcher's buttons, so a check follows the mode even while a
    /// replaced toolbar still waits to be deleted.
    std::vector<QPointer<QToolButton>>            modeButtons;
    QTimer*                                       dockChromeTimer = nullptr;
    QFrame*                                       toast = nullptr;
    QLabel*                                       toastText = nullptr;
    QTimer*                                       toastTimer = nullptr;
    std::unordered_map<std::string, std::vector<QAction*>> commandActions;
    QAction* playAction = nullptr; ///< The primary toolbar button: Play, or Stop while playing.
    QIcon playIcon;
    QIcon stopIcon;
    bool playActive = false;

    void ShowPlayState()
    {
        if (!playAction) return;
        playAction->setText(playActive ? QStringLiteral("Stop") : QStringLiteral("Play"));
        playAction->setIcon(playActive ? stopIcon : playIcon);
        playAction->setToolTip(playActive ? QStringLiteral("Stop the game") : QStringLiteral("Play the game"));
    }

    void StartWorkflowStateTimer()
    {
        workflowStateTimer = new QTimer(window);
        workflowStateTimer->setObjectName(kWorkflowStateTimerObjectName);
        workflowStateTimer->setInterval(100);
        QObject::connect(workflowStateTimer, &QTimer::timeout,
                         workflowStateTimer, [this]
        {
            if (onWorkflowStatePoll)
                onWorkflowStatePoll();
        });
        workflowStateTimer->start();
    }

    explicit Impl(const std::string& title, int w, int h)
    {
        window = new QtMainWindowWidget();
        window->setWindowTitle(QString::fromStdString(title));
        window->resize(w, h);
        window->statusBar()->showMessage("Ready");
        ConfigureDocking();
        StartWorkflowStateTimer();
    }

    Impl(QMainWindow& attachedWindow, QStackedWidget& stack)
        : window(&attachedWindow), centralStack(&stack), ownsWindow(false)
    {
        window->setAnimated(false);
        ConfigureDocking();
        StartWorkflowStateTimer();
    }

    void ConfigureDocking()
    {
        window->setDockNestingEnabled(true);
        // Tabs sit on top of a zone and name its panels, as in a browser.
        window->setTabPosition(Qt::AllDockWidgetAreas, QTabWidget::North);
        dockChromeTimer = new QTimer(window);
        dockChromeTimer->setSingleShot(true);
        dockChromeTimer->setInterval(0);
        QObject::connect(dockChromeTimer, &QTimer::timeout, window,
                         [this] { RefreshDockChrome(); });
        QObject::connect(window, &QMainWindow::tabifiedDockWidgetActivated, window,
                         [this](QDockWidget*) { ScheduleDockChrome(); });
    }

    void ScheduleDockChrome()
    {
        if (dockChromeTimer)
            dockChromeTimer->start();
    }

    /// One name per panel: a panel alone in its zone keeps its title bar,
    /// panels that share a zone are named by their tabs, which close them.
    void RefreshDockChrome()
    {
        for (const auto& [id, dock] : dockMap)
        {
            bool tabbed = false;
            if (!dock->isFloating() && dock->isVisible())
                for (QDockWidget* other : window->tabifiedDockWidgets(dock))
                    if (other->isVisible() && !other->isFloating())
                    {
                        tabbed = true;
                        break;
                    }
            if (auto* bar = dynamic_cast<DockTitleBar*>(dock->titleBarWidget()))
                bar->SetCollapsed(tabbed);
        }
        for (QTabBar* tabs : window->findChildren<QTabBar*>(QString(),
                                                            Qt::FindDirectChildrenOnly))
        {
            if (!tabs->property("sagaDockTabs").toBool())
            {
                tabs->setProperty("sagaDockTabs", true);
                tabs->setObjectName(QStringLiteral("SagaDockTabs"));
                tabs->setElideMode(Qt::ElideNone);
                tabs->setUsesScrollButtons(true);
                tabs->setExpanding(false);
            }
            // Each tab closes its own panel with the same quiet button the
            // panel's title bar has.
            for (int index = 0; index < tabs->count(); ++index)
            {
                if (qobject_cast<QToolButton*>(tabs->tabButton(index, QTabBar::RightSide)))
                    continue;
                auto* close = new QToolButton(tabs);
                close->setObjectName(QStringLiteral("SagaDockTabClose"));
                close->setToolTip(QStringLiteral("Close panel"));
                close->setAutoRaise(true);
                close->setFocusPolicy(Qt::NoFocus);
                close->setFixedSize(18, 18);
                BindThemedIcon(close, [close](const QIcon& icon) { close->setIcon(icon); },
                               EditorIcon::Close, EditorIconSurface::Theme,
                               EditorIconColor::Mono, 10);
                QObject::connect(close, &QToolButton::clicked, tabs, [this, tabs, close]
                {
                    for (int at = 0; at < tabs->count(); ++at)
                    {
                        if (tabs->tabButton(at, QTabBar::RightSide) != close)
                            continue;
                        const QString title = tabs->tabText(at);
                        for (const auto& [id, dock] : dockMap)
                            if (!dock->isFloating() && dock->windowTitle() == title)
                            {
                                dock->close();
                                return;
                            }
                    }
                });
                tabs->setTabButton(index, QTabBar::RightSide, close);
            }
        }
    }

    ~Impl()
    {
        delete toast;
        toast = nullptr;
        if (modeToolbar)
        {
            window->removeToolBar(modeToolbar);
            delete modeToolbar;
            modeToolbar = nullptr;
        }
        if (workflowStateTimer)
        {
            workflowStateTimer->stop();
            workflowStateTimer->disconnect();
            delete workflowStateTimer;
            workflowStateTimer = nullptr;
        }
        if (mainToolbar)
        {
            window->removeToolBar(mainToolbar);
            delete mainToolbar;
            mainToolbar = nullptr;
        }
        for (const auto& [id, dock] : dockMap)
        {
            window->removeDockWidget(dock);
            delete dock;
        }
        dockMap.clear();
        if (centralStack && centralWidget)
        {
            centralStack->removeWidget(centralWidget);
            delete centralWidget;
        }
        if (ownsWindow)
            delete window;
    }

    /// Detach a toolbar that is being replaced. It is deleted once control is
    /// back in the event loop, because one of its own buttons may be the
    /// reason it is replaced.
    void RetireToolbar(QToolBar*& toolbar)
    {
        if (!toolbar)
            return;
        window->removeToolBar(toolbar);
        toolbar->hide();
        toolbar->setObjectName({});
        toolbar->deleteLater();
        toolbar = nullptr;
    }

    /// The mode switcher: one large button per work mode, in the middle of
    /// the workspace toolbar, rebuilt whenever that toolbar is.
    void RebuildWorkModeSwitcher()
    {
        RetireToolbar(modeToolbar);
        if (workModes.empty())
            return;
        QToolBar* host = mainToolbar;
        if (!host)
        {
            modeToolbar = new QToolBar(QStringLiteral("Work Mode"), window);
            modeToolbar->setObjectName(QStringLiteral("SagaWorkModeToolbar"));
            modeToolbar->setMovable(false);
            window->addToolBar(Qt::TopToolBarArea, modeToolbar);
            host = modeToolbar;
        }
        for (QAction* action : host->actions())
            if (action->property("sagaWorkModeSwitcher").toBool())
            {
                host->removeAction(action);
                delete action;
            }

        auto* container = new QWidget(host);
        container->setObjectName(QStringLiteral("SagaWorkModeSwitcher"));
        container->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        auto* row = new QHBoxLayout(container);
        row->setContentsMargins(12, 0, 12, 0);
        row->setSpacing(4);
        row->addStretch(1);
        auto* group = new QButtonGroup(container);
        group->setExclusive(true);
        modeButtons.clear();
        for (const EditorWorkMode& mode : workModes)
        {
            auto* button = new QToolButton(container);
            button->setObjectName(QStringLiteral("SagaWorkModeSwitcher.%1")
                                      .arg(QString::fromStdString(mode.id)));
            button->setProperty("modeId", QString::fromStdString(mode.id));
            button->setText(QString::fromStdString(
                mode.shortName.empty() ? mode.displayName : mode.shortName));
            button->setToolTip(QString::fromStdString(
                mode.displayName + (mode.tagline.empty() ? "" : "\n" + mode.tagline)));
            button->setCheckable(true);
            button->setChecked(mode.id == activeWorkMode);
            button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
            button->setIconSize(QSize(20, 20));
            button->setCursor(Qt::PointingHandCursor);
            SetButtonKind(button, "mode");
            BindThemedIcon(button, [button](const QIcon& icon) { button->setIcon(icon); },
                           WorkModeIcon(mode.iconRole), EditorIconSurface::Theme,
                           EditorIconColor::Category, 20);
            group->addButton(button);
            row->addWidget(button);
            modeButtons.emplace_back(button);
            QObject::connect(button, &QToolButton::clicked, button,
                [this, id = mode.id]
                {
                    if (id == activeWorkMode)
                        return;
                    if (onCommand)
                        onCommand("saga.command.authoring." + id);
                });
        }
        row->addStretch(1);

        QAction* before = nullptr;
        for (QAction* action : host->actions())
            if (action->data().toString() == QLatin1String(kCustomizeEditorCommand))
                before = action;
        QAction* inserted = before ? host->insertWidget(before, container)
                                   : host->addWidget(container);
        inserted->setProperty("sagaWorkModeSwitcher", true);
    }

    void PlaceToast()
    {
        if (!toast)
            return;
        toast->adjustSize();
        const QRect area = window->rect();
        const int statusHeight = window->statusBar() && window->statusBar()->isVisible()
            ? window->statusBar()->height() : 0;
        toast->move(area.center().x() - toast->width() / 2,
                    area.bottom() - statusHeight - toast->height() - 24);
    }

    // ── Helper: translate UIDockArea → Qt::DockWidgetArea ─────────────────────
    static Qt::DockWidgetArea ToDockArea(UIDockArea area)
    {
        switch (area)
        {
            case UIDockArea::Left:   return Qt::LeftDockWidgetArea;
            case UIDockArea::Right:  return Qt::RightDockWidgetArea;
            case UIDockArea::Top:    return Qt::TopDockWidgetArea;
            case UIDockArea::Bottom: return Qt::BottomDockWidgetArea;
            default:                 return Qt::RightDockWidgetArea;
        }
    }
};

// ─── Construction ─────────────────────────────────────────────────────────────

QtUIMainWindow::QtUIMainWindow(const std::string& title, int width, int height)
    : m_impl(std::make_unique<Impl>(title, width, height))
{}

QtUIMainWindow::QtUIMainWindow(QMainWindow& window, QStackedWidget& centralStack)
    : m_impl(std::make_unique<Impl>(window, centralStack))
{}

QtUIMainWindow::~QtUIMainWindow() = default;

// ─── Visibility & Sizing ──────────────────────────────────────────────────────

void QtUIMainWindow::Show()          { m_impl->window->show(); }
void QtUIMainWindow::ShowMaximized() { m_impl->window->showMaximized(); }
void QtUIMainWindow::Hide()          { m_impl->window->hide(); }
void QtUIMainWindow::Close()         { m_impl->window->close(); }

void QtUIMainWindow::SetTitle(const std::string& title)
{
    m_impl->window->setWindowTitle(QString::fromStdString(title));
}

void QtUIMainWindow::SetSize(int width, int height)
{
    m_impl->window->resize(width, height);
}

int QtUIMainWindow::GetWidth()  const noexcept { return m_impl->window->width(); }
int QtUIMainWindow::GetHeight() const noexcept { return m_impl->window->height(); }

// ─── Chrome ───────────────────────────────────────────────────────────────────

void QtUIMainWindow::ApplyShellLayout(const ShellLayout& layout)
{
    m_impl->commandActions.clear();
    QMenuBar* bar = m_impl->window->menuBar();
    bar->setVisible(layout.showMenuBar);
    bar->clear();

    m_impl->window->statusBar()->setVisible(layout.showStatusBar);

    for (const MenuDescriptor& menuDesc : layout.menus)
    {
        QMenu* menu = bar->addMenu(QString::fromStdString(menuDesc.title));

        for (const MenuItemDescriptor& item : menuDesc.items)
        {
            if (item.separator)
            {
                menu->addSeparator();
                continue;
            }

            QAction* action = menu->addAction(QString::fromStdString(item.label));

            // Display the shortcut hint as authored; the actual binding
            // lives in `ShortcutManager`. Empty hints are skipped so we
            // don't show a lonely "Ctrl+" with no key letter.
            if (!item.shortcut.empty())
            {
                action->setShortcut(
                    QKeySequence(QString::fromStdString(item.shortcut)));
            }

            // The descriptor carries the command id, not a handler. We
            // stash the id on the action and let a higher layer
            // (EditorShell) connect the dispatcher to QAction::triggered.
            // This keeps the IUIMainWindow surface decoupled from the
            // command-dispatch service.
            if (!item.commandId.empty())
            {
                m_impl->commandActions[item.commandId].push_back(action);
                action->setData(QString::fromStdString(item.commandId));
                QObject::connect(action, &QAction::triggered,
                    [this, action]()
                    {
                        if (!m_impl->onCommand)
                            return;
                        m_impl->onCommand(action->data().toString().toStdString());
                    });
            }
        }
    }

    m_impl->RetireToolbar(m_impl->mainToolbar);

    if (!layout.mainToolbarItems.empty())
    {
        m_impl->mainToolbar = new QToolBar(QStringLiteral("Workspace"), m_impl->window);
        m_impl->mainToolbar->setObjectName(QStringLiteral("SagaEditorWorkspaceToolbar"));
        m_impl->mainToolbar->setMovable(false);
        m_impl->mainToolbar->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        m_impl->mainToolbar->setIconSize(QSize(16, 16));
        m_impl->mainToolbar->setVisible(layout.showMainToolbar);

        for (const MenuItemDescriptor& item : layout.mainToolbarItems)
        {
            if (item.separator)
            {
                m_impl->mainToolbar->addSeparator();
                continue;
            }

            QAction* action =
                m_impl->mainToolbar->addAction(QString::fromStdString(item.label));
            if (!item.commandId.empty())
            {
                m_impl->commandActions[item.commandId].push_back(action);
                action->setData(QString::fromStdString(item.commandId));
                QObject::connect(action, &QAction::triggered,
                    [this, action]()
                    {
                        if (!m_impl->onCommand)
                            return;
                        m_impl->onCommand(action->data().toString().toStdString());
                    });
            }

            // Toolbar buttons are ghost buttons (the stylesheet's default for
            // QToolButton); Play alone is primary, with its icon in the
            // primary button's text color.
            const bool primary = item.commandId == kPrimaryToolbarCommand;
            if (primary)
            {
                if (auto* button = qobject_cast<QToolButton*>(
                        m_impl->mainToolbar->widgetForAction(action)))
                    SetButtonKind(button, "primary");
                m_impl->playAction = action;
                QObject::connect(action, &QObject::destroyed, m_impl->window,
                    [impl = m_impl.get(), action] { if (impl->playAction == action) impl->playAction = nullptr; });
                Impl* impl = m_impl.get();
                BindThemedIcon(m_impl->mainToolbar,
                    [impl](const QIcon& drawn) { impl->playIcon = drawn; impl->ShowPlayState(); },
                    EditorIcon::Play, EditorIconSurface::Inverse, EditorIconColor::Mono);
                BindThemedIcon(m_impl->mainToolbar,
                    [impl](const QIcon& drawn) { impl->stopIcon = drawn; impl->ShowPlayState(); },
                    EditorIcon::Stop, EditorIconSurface::Inverse, EditorIconColor::Mono);
                continue;
            }
            if (const std::optional<ToolbarIcon> icon = ToolbarIconFor(item.commandId))
            {
                BindThemedIcon(m_impl->mainToolbar,
                               [action](const QIcon& drawn) { action->setIcon(drawn); },
                               icon->icon,
                               primary ? EditorIconSurface::Inverse : EditorIconSurface::Theme,
                               icon->color);
                // Play keeps its label; the other commands show their icon
                // and name it in the tooltip, so the mode switcher has room.
                if (!primary)
                {
                    action->setToolTip(QString::fromStdString(item.label));
                    if (auto* button = qobject_cast<QToolButton*>(
                            m_impl->mainToolbar->widgetForAction(action)))
                        button->setToolButtonStyle(Qt::ToolButtonIconOnly);
                }
            }
        }

        m_impl->window->addToolBar(Qt::TopToolBarArea, m_impl->mainToolbar);
    }
    m_impl->RebuildWorkModeSwitcher();
}

void QtUIMainWindow::SetStatusMessage(const std::string& message)
{
    m_impl->window->statusBar()->showMessage(QString::fromStdString(message));
}

void QtUIMainWindow::SetPlayActive(bool active)
{
    m_impl->playActive = active;
    m_impl->ShowPlayState();
}

bool QtUIMainWindow::RevealFolder(const std::filesystem::path& folder)
{
    // Headless runs (tests, CI) never open a file browser.
    if (QGuiApplication::platformName() == QStringLiteral("offscreen")) return false;
    return QDesktopServices::openUrl(QUrl::fromLocalFile(
        QString::fromStdWString(folder.wstring())));
}

bool QtUIMainWindow::AskYesNo(const std::string& title, const std::string& question)
{
    if (QGuiApplication::platformName() == QStringLiteral("offscreen")) return false;
    return QMessageBox::question(m_impl->window, QString::fromStdString(title),
               QString::fromStdString(question), QMessageBox::Yes | QMessageBox::No,
               QMessageBox::Yes) == QMessageBox::Yes;
}

std::optional<std::string> QtUIMainWindow::AskText(const std::string& title,
    const std::string& question, const std::string& suggestion)
{
    if (QGuiApplication::platformName() == QStringLiteral("offscreen")) return std::nullopt;
    bool accepted = false;
    const auto text = QInputDialog::getText(m_impl->window, QString::fromStdString(title),
        QString::fromStdString(question), QLineEdit::Normal,
        QString::fromStdString(suggestion), &accepted).trimmed();
    if (!accepted || text.isEmpty()) return std::nullopt;
    return text.toStdString();
}

void QtUIMainWindow::SetCommandEnabled(const std::string& commandId, bool enabled)
{
    const auto it = m_impl->commandActions.find(commandId);
    if (it == m_impl->commandActions.end())
        return;
    for (QAction* action : it->second)
        action->setEnabled(enabled);
}

void QtUIMainWindow::SetCommandChecked(const std::string& commandId, bool checked)
{
    const auto it = m_impl->commandActions.find(commandId);
    if (it == m_impl->commandActions.end())
        return;
    for (QAction* action : it->second)
    {
        action->setCheckable(true);
        action->setChecked(checked);
    }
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

void QtUIMainWindow::ApplyWorkModeLayout(const WorkModeLayout& layout)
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

    // The group under the scene is placed before the strip below it.
    std::vector<const WorkModeDockGroup*> ordered;
    for (const char* area : {"left", "right", "bottom", "bottom_strip"})
        for (const WorkModeDockGroup& group : layout.groups)
            if (group.area == area)
                ordered.push_back(&group);

    for (const WorkModeDockGroup* group : ordered)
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
                else
                {
                    window->addDockWidget(WorkModeDockArea(group->area), dock);
                }
                first = dock;
                continue;
            }
            window->addDockWidget(WorkModeDockArea(group->area), dock);
            window->tabifyDockWidget(first, dock);
        }
        if (!first)
            continue;
        if (group->area == "bottom")
            bottomFirst = first;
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
    // once the panels of this mode are shown.
    QTimer::singleShot(0, window,
        [window, horizontalDocks, horizontalSizes, verticalDocks, verticalSizes, firstTabs]
        {
            // Panels shown for this mode settle their own minimum sizes first,
            // so a Code Box that now opens on C# can be given its mode's height.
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

void QtUIMainWindow::SetWorkModes(const std::vector<EditorWorkMode>& modes,
                                  const std::string& activeModeId)
{
    const bool sameModes = modes.size() == m_impl->workModes.size() &&
        std::equal(modes.begin(), modes.end(), m_impl->workModes.begin(),
                   [](const EditorWorkMode& a, const EditorWorkMode& b) { return a.id == b.id; });
    m_impl->activeWorkMode = activeModeId;
    if (!sameModes)
    {
        m_impl->workModes = modes;
        m_impl->RebuildWorkModeSwitcher();
        return;
    }
    // Same modes: only the checked button changes.
    for (const QPointer<QToolButton>& button : m_impl->modeButtons)
        if (button)
            button->setChecked(button->property("modeId").toString().toStdString() ==
                               activeModeId);
}

void QtUIMainWindow::ShowToast(const std::string& message)
{
    if (message.empty())
        return;
    if (!m_impl->toast)
    {
        auto* toast = new QFrame(m_impl->window);
        toast->setObjectName(QStringLiteral("SagaToast"));
        toast->setAttribute(Qt::WA_StyledBackground, true);
        SetStyleRole(toast, "toast");
        auto* row = new QHBoxLayout(toast);
        row->setContentsMargins(16, 10, 16, 10);
        m_impl->toastText = new QLabel(toast);
        m_impl->toastText->setObjectName(QStringLiteral("SagaToastText"));
        m_impl->toastText->setWordWrap(true);
        m_impl->toastText->setMaximumWidth(560);
        row->addWidget(m_impl->toastText);
        m_impl->toastTimer = new QTimer(toast);
        m_impl->toastTimer->setSingleShot(true);
        QObject::connect(m_impl->toastTimer, &QTimer::timeout, toast, &QWidget::hide);
        m_impl->toast = toast;
    }
    m_impl->toastText->setText(QString::fromStdString(message));
    m_impl->PlaceToast();
    m_impl->toast->show();
    m_impl->toast->raise();
    m_impl->toastTimer->start(kToastMilliseconds);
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

    QObject::connect(dock, &QDockWidget::visibilityChanged, dock,
                     [this](bool) { m_impl->ScheduleDockChrome(); });
    QObject::connect(dock, &QDockWidget::topLevelChanged, dock,
                     [this](bool) { m_impl->ScheduleDockChrome(); });
    QObject::connect(dock, &QDockWidget::dockLocationChanged, dock,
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

// ─── Events ───────────────────────────────────────────────────────────────────

void QtUIMainWindow::SetOnClose(CloseCallback cb)
{
    if (auto* owned = dynamic_cast<QtMainWindowWidget*>(m_impl->window))
        owned->onClose = std::move(cb);
}

void QtUIMainWindow::SetOnCommand(CommandCallback cb)
{
    m_impl->onCommand = std::move(cb);
}

void QtUIMainWindow::SetOnWorkflowStatePoll(WorkflowStateCallback cb)
{
    m_impl->onWorkflowStatePoll = std::move(cb);
}

QMainWindow* QtUIMainWindow::Window() const noexcept
{
    return m_impl->window;
}

} // namespace SagaEditor
