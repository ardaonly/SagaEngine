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
#include <QToolBar>
#include <QTimer>
#include <QKeySequence>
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

/// The work mode switcher sits just before this toolbar command.
constexpr const char* kCustomizeEditorCommand = "saga.command.editor.customize";

constexpr int kToastMilliseconds = 4000;

/// Commands that act on the whole project; the project button lists them.
bool IsProjectCommand(const std::string& commandId)
{
    return commandId == "saga.command.file.new_project" ||
           commandId == "saga.command.file.open_project" ||
           commandId == "saga.command.file.close_project" ||
           commandId == "saga.command.file.export_game";
}

/// The project's name from a window title such as "Saga — Blockout •". The
/// dot marks unsaved changes, which the Saved button shows instead.
QString ProjectNameFromTitle(QString title)
{
    const QString dash = QStringLiteral(" \u2014 ");
    const int at = title.indexOf(dash);
    if (at < 0)
        return {};
    title = title.mid(at + dash.size());
    if (title.endsWith(QStringLiteral(" \u2022")))
        title.chop(2);
    return title.trimmed();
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

Qt::DockWidgetArea WorkModeDockArea(const std::string& area)
{
    if (area == "left") return Qt::LeftDockWidgetArea;
    if (area == "right" || area == "right_below") return Qt::RightDockWidgetArea;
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
    /// Full Control's second row: its pages as tabs, Go to symbol and Build.
    QToolBar*                                     fullControlBar = nullptr;
    QObject*                                      editorContext = nullptr;
    QObject*                                      commandContext = nullptr;
    std::vector<EditorWorkMode>                   workModes;
    std::string                                   activeWorkMode;
    /// The switcher's buttons, so a check follows the mode even while a
    /// replaced toolbar still waits to be deleted.
    std::vector<QPointer<QToolButton>>            modeButtons;
    QTimer*                                       dockChromeTimer = nullptr;
    QFrame*                                       toast = nullptr;
    QLabel*                                       toastText = nullptr;
    /// A panel shown as the whole page, as Quick's Blocks page: the host it
    /// sits in, its content while it is there, and the docks it hid with
    /// whether each showed, so the scene comes back as it was.
    QWidget*                                      pageHost = nullptr;
    std::string                                   pagePanelId;
    QPointer<QWidget>                             pageContent;
    std::vector<std::pair<QPointer<QDockWidget>, bool>> pageDocks;
    /// Full Control's Code Box page puts the code in the middle and keeps
    /// the docks around it: Problems and Console under it, the selection
    /// beside it. Only the Code Box's own dock waits for the scene.
    bool                                          pageKeepsDocks = false;
    QTimer*                                       toastTimer = nullptr;
    std::unordered_map<std::string, std::vector<QAction*>> commandActions;
    QAction* playAction = nullptr; ///< The primary toolbar button: Play, or Stop while playing.
    QIcon playIcon;
    QIcon stopIcon;
    bool playActive = false;
    /// The header's parts: the project button, the Saved state, the arrow
    /// beside Play, and the point the mode tabs are inserted before.
    QPointer<QToolButton> projectButton;
    QPointer<QToolButton> saveButton;
    QPointer<QToolButton> playOptionsButton;
    QAction* headerRightMarker = nullptr;
    bool saveDirty = false;
    bool hidWindowMenuBar = false;
    /// The status bar's parts: a mark and a word for the state, where the
    /// creator is, the latest message, and keys on the right.
    QWidget* statusRow = nullptr;
    QLabel* statusMark = nullptr;
    QLabel* statusState = nullptr;
    QLabel* statusContext = nullptr;
    QFrame* statusContextDivider = nullptr;
    QLabel* statusMessage = nullptr;
    QLabel* statusHint = nullptr;
    /// While the game runs: the keys that play it, in key boxes, and their words.
    QWidget* statusControls = nullptr;
    std::vector<std::string> shownControlKeys;
    std::string shownControlWords;
    /// Restart beside Stop while the game runs.
    QPointer<QAction> restartAction;
    UIStatusState shownState = UIStatusState::Ready;
    bool stateShown = false;

    void EnsureStatusRow()
    {
        if (statusRow)
            return;
        QStatusBar* bar = window->statusBar();
        bar->clearMessage();
        statusRow = new QWidget(bar);
        statusRow->setObjectName(QStringLiteral("SagaStatusRow"));
        auto* row = new QHBoxLayout(statusRow);
        row->setContentsMargins(8, 0, 8, 0);
        row->setSpacing(6);
        statusMark = new QLabel(statusRow);
        statusMark->setFixedSize(14, 14);
        statusState = new QLabel(statusRow);
        statusState->setObjectName(QStringLiteral("SagaStatusState"));
        SetStyleRole(statusState, "statusState");
        const auto divider = [this]
        {
            auto* line = new QFrame(statusRow);
            SetStyleRole(line, "statusDivider");
            line->setFixedSize(1, 14);
            return line;
        };
        statusContext = new QLabel(statusRow);
        statusContext->setObjectName(QStringLiteral("SagaStatusContext"));
        statusMessage = new QLabel(statusRow);
        statusMessage->setObjectName(QStringLiteral("SagaStatusMessage"));
        SetStyleRole(statusMessage, "statusMessage");
        statusMessage->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        row->addWidget(statusMark);
        row->addWidget(statusState);
        row->addSpacing(10);
        statusContextDivider = divider();
        row->addWidget(statusContextDivider);
        row->addSpacing(10);
        row->addWidget(statusContext);
        row->addSpacing(16);
        row->addWidget(statusMessage, 1);
        bar->addWidget(statusRow, 1);
        statusControls = new QWidget(bar);
        statusControls->setObjectName(QStringLiteral("SagaStatusControls"));
        auto* controls = new QHBoxLayout(statusControls);
        controls->setContentsMargins(0, 0, 12, 0);
        controls->setSpacing(4);
        statusControls->hide();
        bar->addPermanentWidget(statusControls);
        statusHint = new QLabel(bar);
        statusHint->setObjectName(QStringLiteral("SagaStatusHint"));
        SetStyleRole(statusHint, "statusMessage");
        bar->addPermanentWidget(statusHint);
        statusContextDivider->hide();
        statusContext->hide();
        ShowStatusState(UIStatusState::Ready, "Ready");
    }

    void ShowStatusState(UIStatusState state, const std::string& label)
    {
        const QString text = QString::fromStdString(label);
        if (stateShown && state == shownState && statusState->text() == text)
            return;
        stateShown = true;
        shownState = state;
        statusState->setText(text);
        const auto mark = [this](EditorIcon icon)
        {
            statusMark->setPixmap(MakeEditorIcon(icon, EditorIconSurface::Theme,
                EditorIconColor::Category, 14).pixmap(14, 14));
        };
        switch (state)
        {
            case UIStatusState::Ready: mark(EditorIcon::Success); break;
            case UIStatusState::Working: mark(EditorIcon::Info); break;
            case UIStatusState::Problem: mark(EditorIcon::Error); break;
            case UIStatusState::Playing:
            {
                // A green dot, as on a recording light: the game is running.
                QPixmap dot(QSize(14, 14) * 2);
                dot.setDevicePixelRatio(2.0);
                dot.fill(Qt::transparent);
                QPainter painter(&dot);
                painter.setRenderHint(QPainter::Antialiasing, true);
                painter.setPen(Qt::NoPen);
                painter.setBrush(IsDarkTheme() ? QColor(QStringLiteral("#8FCB78"))
                                               : QColor(QStringLiteral("#2E8A4C")));
                painter.drawEllipse(QRectF(3, 3, 8, 8));
                painter.end();
                statusMark->setPixmap(dot);
                break;
            }
        }
    }

    void ShowPlayState()
    {
        if (playOptionsButton)
            playOptionsButton->setEnabled(!playActive);
        if (restartAction)
            restartAction->setVisible(playActive);
        if (!playAction) return;
        playAction->setText(playActive ? QStringLiteral("Stop") : QStringLiteral("Play"));
        playAction->setIcon(playActive ? stopIcon : playIcon);
        playAction->setToolTip(playActive ? QStringLiteral("Stop the game") : QStringLiteral("Play the game"));
    }

    /// "Saved" while nothing waits to be saved; "Save" when something does.
    void ShowSaveState()
    {
        if (!saveButton) return;
        saveButton->setText(saveDirty ? QStringLiteral("Save") : QStringLiteral("Saved"));
        saveButton->setToolTip(saveDirty ? QStringLiteral("Save your changes (Ctrl+S)")
                                         : QStringLiteral("Every change is saved"));
        saveButton->setProperty("dirty", saveDirty);
        saveButton->style()->unpolish(saveButton);
        saveButton->style()->polish(saveButton);
    }

    void ShowProjectName()
    {
        if (!projectButton) return;
        const QString name = ProjectNameFromTitle(window->windowTitle());
        projectButton->setText(name.isEmpty() ? QStringLiteral("Project") : name);
    }

    /// Ties a menu or toolbar action to its command, so the shell can enable,
    /// check and run it by id.
    void BindCommand(QAction* action, const std::string& commandId)
    {
        commandActions[commandId].push_back(action);
        action->setData(QString::fromStdString(commandId));
        QObject::connect(action, &QAction::triggered, commandContext, [this, action]
        {
            if (onCommand)
                onCommand(action->data().toString().toStdString());
        });
    }

    void FillMenu(QMenu* menu, const std::vector<MenuItemDescriptor>& items)
    {
        for (const MenuItemDescriptor& item : items)
        {
            if (item.separator)
            {
                menu->addSeparator();
                continue;
            }
            QAction* action = menu->addAction(QString::fromStdString(item.label));
            // The shortcut is shown as authored; ShortcutManager binds it.
            if (!item.shortcut.empty())
                action->setShortcut(QKeySequence(QString::fromStdString(item.shortcut)));
            if (!item.commandId.empty())
                BindCommand(action, item.commandId);
        }
    }

    void StartWorkflowStateTimer()
    {
        auto* workflowStateTimer = new QTimer(editorContext);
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
        editorContext = new QObject(window);
        commandContext = new QObject(editorContext);
        dockChromeTimer = new QTimer(editorContext);
        dockChromeTimer->setObjectName(QStringLiteral("SagaEditorDockChromeTimer"));
        dockChromeTimer->setSingleShot(true);
        dockChromeTimer->setInterval(0);
        QObject::connect(dockChromeTimer, &QTimer::timeout, editorContext,
                         [this] { RefreshDockChrome(); });
        QObject::connect(window, &QMainWindow::tabifiedDockWidgetActivated, editorContext,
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
            // A panel whose own tab row names it (the Kit) needs no bar either.
            const bool named = dock->widget() &&
                dock->widget()->property("sagaNamedByOwnTabs").toBool();
            if (auto* bar = dynamic_cast<DockTitleBar*>(dock->titleBarWidget()))
                bar->SetCollapsed(tabbed || named);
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
                QObject::connect(close, &QToolButton::clicked, editorContext, [this, tabs, close]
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

    void ShowPage(const std::string& panelId, bool keepDocks = false)
    {
        if (pagePanelId == panelId && pageKeepsDocks == keepDocks) return;
        LeavePage();
        const auto dock = dockMap.find(panelId);
        if (dock == dockMap.end() || !dock->second->widget()) return;
        if (!pageHost)
        {
            pageHost = new QWidget();
            pageHost->setObjectName(QStringLiteral("SagaEditorPage"));
            auto* layout = new QVBoxLayout(pageHost);
            layout->setContentsMargins(0, 0, 0, 0);
            layout->setSpacing(0);
        }
        pagePanelId = panelId;
        pageKeepsDocks = keepDocks;
        pageDocks.clear();
        for (const auto& [id, other] : dockMap)
        {
            if (keepDocks && other != dock->second) continue;
            pageDocks.emplace_back(other, other->isVisible());
            other->hide();
        }
        pageContent = dock->second->widget();
        pageHost->layout()->addWidget(pageContent);
        pageContent->show();
        if (centralStack)
        {
            if (centralStack->indexOf(pageHost) < 0) centralStack->addWidget(pageHost);
            centralStack->setCurrentWidget(pageHost);
        }
        else
        {
            if (QWidget* scene = window->takeCentralWidget()) scene->hide();
            window->setCentralWidget(pageHost);
            pageHost->show();
        }
        SyncFullControlTabs();
    }

    void LeavePage()
    {
        if (pagePanelId.empty()) return;
        const auto dock = dockMap.find(pagePanelId);
        if (pageContent && dock != dockMap.end()) dock->second->setWidget(pageContent);
        if (centralStack)
        {
            if (centralWidget) centralStack->setCurrentWidget(centralWidget);
        }
        else if (window->centralWidget() == pageHost)
        {
            // The window keeps the page host, unshown, for the next page.
            (void)window->takeCentralWidget();
            pageHost->hide();
            if (centralWidget)
            {
                window->setCentralWidget(centralWidget);
                centralWidget->show();
            }
        }
        for (auto& [other, shown] : pageDocks)
            if (other) other->setVisible(shown);
        pageDocks.clear();
        pageContent = nullptr;
        pagePanelId.clear();
        pageKeepsDocks = false;
        if (dockChromeTimer) ScheduleDockChrome();
        SyncFullControlTabs();
    }

    /// The second row's tab follows what the middle shows: the code once it
    /// is there, the scene once it is back.
    void SyncFullControlTabs()
    {
        if (!fullControlBar) return;
        const bool code = pageKeepsDocks && pagePanelId == "saga.panel.code_box";
        const char* tab = code ? "SagaFullControlPageCodeBox" : pagePanelId.empty() ? "SagaFullControlPageScene" : nullptr;
        if (auto* button = tab ? fullControlBar->findChild<QToolButton*>(QString::fromLatin1(tab)) : nullptr)
            button->setChecked(true);
    }

    ~Impl()
    {
        LeavePage();
        if (pageHost)
        {
            if (centralStack) centralStack->removeWidget(pageHost);
            delete pageHost;
            pageHost = nullptr;
        }
        // The product window survives ReturnHome. Disconnect the editor before
        // restoring its menu bar or removing docks that can still emit signals.
        delete editorContext;
        editorContext = nullptr;
        commandContext = nullptr;
        dockChromeTimer = nullptr;

        // A window the editor borrowed gets its menu bar back.
        if (!ownsWindow && hidWindowMenuBar && window->menuWidget())
            window->menuWidget()->setVisible(true);
        // The status bar's parts belong to the editor, not to a borrowed window.
        delete statusRow;
        statusRow = nullptr;
        delete statusHint;
        statusHint = nullptr;
        delete statusControls;
        statusControls = nullptr;
        delete toast;
        toast = nullptr;
        if (modeToolbar)
        {
            window->removeToolBar(modeToolbar);
            delete modeToolbar;
            modeToolbar = nullptr;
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

    /// Full Control's second row, as in the editor design: the pages a
    /// programmer moves between (Project, Code Box, Scene, Packages and
    /// Performance), then Go to symbol and Build on the right. Only Full
    /// Control shows it; each tab opens its panel the way View does.
    void SyncFullControlBar()
    {
        const bool wanted = activeWorkMode == "full-control";
        if (!wanted)
        {
            // The code goes back under the scene with the mode that put it there.
            if (pageKeepsDocks) LeavePage();
            if (fullControlBar) fullControlBar->hide();
            return;
        }
        if (fullControlBar)
        {
            fullControlBar->show();
            return;
        }
        window->addToolBarBreak(Qt::TopToolBarArea);
        fullControlBar = new QToolBar(QStringLiteral("Full Control"), window);
        fullControlBar->setObjectName(QStringLiteral("SagaFullControlBar"));
        fullControlBar->setMovable(false);
        fullControlBar->setFloatable(false);
        window->addToolBar(Qt::TopToolBarArea, fullControlBar);

        auto* tabs = new QWidget(fullControlBar);
        tabs->setObjectName(QStringLiteral("SagaFullControlPages"));
        auto* row = new QHBoxLayout(tabs);
        row->setContentsMargins(8, 0, 8, 0);
        row->setSpacing(20);
        auto* group = new QButtonGroup(tabs);
        group->setExclusive(true);
        struct Page { const char* name; const char* label; const char* command; };
        static constexpr Page kPages[] = {
            {"Project", "Project", "saga.command.view.project_sources"},
            {"CodeBox", "Code Box", ""},
            {"Scene", "Scene", ""},
            {"Packages", "Packages", "saga.command.view.packages"},
            {"Performance", "Performance", "saga.command.view.performance_transition"},
        };
        for (const auto& page : kPages)
        {
            auto* tab = new QToolButton(tabs);
            tab->setObjectName(QStringLiteral("SagaFullControlPage") + QString::fromLatin1(page.name));
            tab->setText(QString::fromLatin1(page.label));
            tab->setCheckable(true);
            tab->setAutoRaise(true);
            SetButtonKind(tab, "inspectorTab");
            group->addButton(tab);
            row->addWidget(tab);
            const std::string command = page.command;
            const bool code = std::string_view(page.name) == "CodeBox";
            QObject::connect(tab, &QToolButton::clicked, tab, [this, command, code]
            {
                // The scene is the window's middle: showing it closes a page.
                // Code Box puts the code there instead, as in the editor
                // design, with the docks kept around it.
                if (code) ShowPage("saga.panel.code_box", true);
                else if (command.empty()) LeavePage();
                else if (onCommand) onCommand(command);
            });
            if (std::string_view(page.name) == "Scene") tab->setChecked(true);
        }
        fullControlBar->addWidget(tabs);

        auto* spacer = new QWidget(fullControlBar);
        spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        fullControlBar->addWidget(spacer);

        auto* symbol = new QToolButton(fullControlBar);
        symbol->setObjectName(QStringLiteral("SagaFullControlGoToSymbol"));
        symbol->setText(QStringLiteral("Go to symbol"));
        symbol->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        symbol->setAutoRaise(true);
        symbol->setToolTip(QStringLiteral("Find a type, field or method of the open script. "
                                          "Ctrl+T does the same in the Code Box."));
        BindThemedIcon(symbol, [symbol](const QIcon& icon) { symbol->setIcon(icon); }, EditorIcon::Search,
                       EditorIconSurface::Theme, EditorIconColor::Mono);
        QObject::connect(symbol, &QToolButton::clicked, symbol, [this]
        { if (onCommand) onCommand("saga.command.script.symbols"); });
        fullControlBar->addWidget(symbol);
        auto* keys = new QLabel(QStringLiteral("Ctrl + T"), fullControlBar);
        keys->setObjectName(QStringLiteral("SagaFullControlKeys"));
        SetStyleRole(keys, "muted");
        fullControlBar->addWidget(keys);
        fullControlBar->addSeparator();

        auto* build = new QToolButton(fullControlBar);
        build->setObjectName(QStringLiteral("SagaFullControlBuild"));
        build->setText(QStringLiteral("Build"));
        build->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        build->setAutoRaise(true);
        build->setToolTip(QStringLiteral("Export the game to a folder you can share"));
        BindThemedIcon(build, [build](const QIcon& icon) { build->setIcon(icon); }, EditorIcon::Export,
                       EditorIconSurface::Theme, EditorIconColor::Mono);
        QObject::connect(build, &QToolButton::clicked, build, [this]
        { if (onCommand) onCommand("saga.command.file.export_game"); });
        fullControlBar->addWidget(build);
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
        row->setSpacing(headerRightMarker && host == mainToolbar ? 0 : 4);
        row->addStretch(1);
        auto* group = new QButtonGroup(container);
        group->setExclusive(true);
        modeButtons.clear();
        // One editor offers no modes to switch between, so the header keeps
        // its room and shows no switch.
        if (workModes.size() > 1)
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
            // In the header the modes are tabs, as in the design: the open
            // one is underlined in Saga blue.
            const bool tab = host == mainToolbar && headerRightMarker != nullptr;
            const int iconSize = tab ? 16 : 20;
            button->setIconSize(QSize(iconSize, iconSize));
            button->setCursor(Qt::PointingHandCursor);
            SetButtonKind(button, tab ? "modeTab" : "mode");
            BindThemedIcon(button, [button](const QIcon& icon) { button->setIcon(icon); },
                           WorkModeIcon(mode.iconRole), EditorIconSurface::Theme,
                           EditorIconColor::Category, iconSize);
            group->addButton(button);
            row->addWidget(button);
            modeButtons.emplace_back(button);
            QObject::connect(button, &QToolButton::clicked, commandContext,
                [this, id = mode.id]
                {
                    if (id == activeWorkMode)
                        return;
                    if (onCommand)
                        onCommand("saga.command.authoring." + id);
                });
        }
        row->addStretch(1);

        QAction* before = host == mainToolbar ? headerRightMarker : nullptr;
        if (!before)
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
    // the brand, the project, the menus, the mode tabs and the commands.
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
        impl.RebuildWorkModeSwitcher();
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
    const MenuDescriptor* modeMenu = nullptr;
    std::vector<MenuItemDescriptor> projectItems;
    for (const MenuDescriptor& menuDesc : layout.menus)
    {
        if (menuDesc.title == "Play") playMenu = &menuDesc;
        if (menuDesc.title == "Layout") modeMenu = &menuDesc;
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
        bool modePlaced = false;
        for (const MenuDescriptor& menuDesc : layout.menus)
        {
            if (&menuDesc == playMenu || &menuDesc == modeMenu)
                continue;
            QMenu* menu = menus->addMenu(QString::fromStdString(menuDesc.title));
            impl.FillMenu(menu, menuDesc.items);
            if (menuDesc.title == "View" && modeMenu)
            {
                menu->addSeparator();
                impl.FillMenu(menu->addMenu(QStringLiteral("Layout")), modeMenu->items);
                modePlaced = true;
            }
        }
        if (modeMenu && !modePlaced)
            impl.FillMenu(menus->addMenu(QString::fromStdString(modeMenu->title)),
                          modeMenu->items);
        bar->addWidget(menuBox);
    }

    // The mode tabs go between the menus and the commands.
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
    const MenuItemDescriptor* twoD = nullptr;
    for (const MenuItemDescriptor& item : layout.mainToolbarItems)
    {
        if (item.separator) continue;
        if (item.commandId == kPrimaryToolbarCommand) play = &item;
        else if (item.commandId == "saga.command.file.save") save = &item;
        else if (item.commandId == "saga.command.edit.undo") undo = &item;
        else if (item.commandId == "saga.command.edit.redo") redo = &item;
        else if (item.commandId == kCustomizeEditorCommand) customize = &item;
        else if (item.commandId == "saga.command.scene.two_dimensional") twoD = &item;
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
    if (twoD)
    {
        QAction* action = bar->addAction(QString::fromStdString(twoD->label));
        impl.BindCommand(action, twoD->commandId);
    }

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
    if (customize)
        addIconCommand(*customize);

    impl.window->addToolBar(Qt::TopToolBarArea, bar);
    impl.ShowPlayState();
    impl.RebuildWorkModeSwitcher();
}

void QtUIMainWindow::SetStatusMessage(const std::string& message)
{
    m_impl->EnsureStatusRow();
    const QString text = QString::fromStdString(message);
    m_impl->statusMessage->setText(text);
    m_impl->statusMessage->setToolTip(text);
}

void QtUIMainWindow::SetStatusState(UIStatusState state, const std::string& label)
{
    m_impl->EnsureStatusRow();
    m_impl->ShowStatusState(state, label);
}

void QtUIMainWindow::SetStatusContext(const std::string& context)
{
    m_impl->EnsureStatusRow();
    const QString text = QString::fromStdString(context);
    if (m_impl->statusContext->text() == text && m_impl->statusContext->isVisible() == !text.isEmpty())
        return;
    m_impl->statusContext->setText(text);
    m_impl->statusContext->setVisible(!text.isEmpty());
    m_impl->statusContextDivider->setVisible(!text.isEmpty());
}

void QtUIMainWindow::SetStatusHint(const std::string& hint)
{
    m_impl->EnsureStatusRow();
    const QString text = QString::fromStdString(hint);
    if (m_impl->statusHint->text() != text)
        m_impl->statusHint->setText(text);
}

void QtUIMainWindow::SetStatusControls(const std::vector<std::string>& keys, const std::string& words)
{
    m_impl->EnsureStatusRow();
    auto& impl = *m_impl;
    if (impl.shownControlKeys == keys && impl.shownControlWords == words)
        return;
    impl.shownControlKeys = keys;
    impl.shownControlWords = words;
    auto* layout = impl.statusControls->layout();
    while (QLayoutItem* item = layout->takeAt(0))
    {
        delete item->widget();
        delete item;
    }
    for (const std::string& key : keys)
    {
        auto* cap = new QLabel(QString::fromStdString(key), impl.statusControls);
        cap->setObjectName(QStringLiteral("SagaStatusKey"));
        SetStyleRole(cap, "keycap");
        cap->setAlignment(Qt::AlignCenter);
        layout->addWidget(cap);
    }
    if (!words.empty())
    {
        auto* text = new QLabel(QString::fromStdString(words), impl.statusControls);
        text->setObjectName(QStringLiteral("SagaStatusControlsWords"));
        SetStyleRole(text, "statusMessage");
        static_cast<QHBoxLayout*>(layout)->addSpacing(4);
        layout->addWidget(text);
    }
    impl.statusControls->setVisible(!keys.empty());
}

void QtUIMainWindow::SetPlayActive(bool active)
{
    if (m_impl->playActive == active) return;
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
    if (commandId == "saga.command.file.save" && m_impl->saveDirty != enabled)
    {
        m_impl->saveDirty = enabled;
        m_impl->ShowSaveState();
    }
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
    m_impl->LeavePage();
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
    m_impl->LeavePage();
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
    std::vector<const WorkModeDockGroup*> ordered;
    for (const char* area : {"left", "right", "right_below", "bottom", "bottom_strip"})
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
                else if (group->area == "right_below" && rightFirst)
                {
                    window->addDockWidget(Qt::RightDockWidgetArea, dock);
                    window->splitDockWidget(rightFirst, dock, Qt::Vertical);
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
    // once the panels of this mode are shown.
    QTimer::singleShot(0, m_impl->editorContext,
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
    m_impl->SyncFullControlBar();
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
    // Another panel brings the scene back; the page's own panel is already in
    // view. Beside the code in the middle, a dock opens where it is.
    if (!m_impl->pagePanelId.empty() && panelId != m_impl->pagePanelId &&
        !(m_impl->pageKeepsDocks && m_impl->dockMap.count(panelId)))
        m_impl->LeavePage();
    if (panelId == m_impl->pagePanelId)
    {
        if (m_impl->pageContent) m_impl->pageContent->setFocus();
        return;
    }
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
    // Over a page, a dock is shown or hidden once the scene is back.
    if (!m_impl->pagePanelId.empty())
    {
        if (panelId == m_impl->pagePanelId)
        {
            if (!visible) m_impl->LeavePage();
            else return;
        }
        else
        {
            for (auto& [dock, shown] : m_impl->pageDocks)
                if (dock && dock->objectName().toStdString() == panelId) shown = visible;
            if (m_impl->dockMap.count(panelId) && !m_impl->pageKeepsDocks) return;
        }
    }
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

void QtUIMainWindow::ShowPanelAsPage(const std::string& panelId) { m_impl->ShowPage(panelId); }

void QtUIMainWindow::ShowScene() { m_impl->LeavePage(); }

std::string QtUIMainWindow::PagePanel() const { return m_impl->pagePanelId; }

std::vector<uint8_t> QtUIMainWindow::SaveState() const
{
    // A page is a moment, not a layout: the saved layout is the scene's.
    m_impl->LeavePage();
    const QByteArray raw = m_impl->window->saveState();
    return std::vector<uint8_t>(raw.begin(), raw.end());
}

bool QtUIMainWindow::RestoreState(const std::vector<uint8_t>& state)
{
    m_impl->LeavePage();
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
