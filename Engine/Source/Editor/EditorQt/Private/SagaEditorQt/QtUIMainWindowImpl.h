// SPDX-License-Identifier: MPL-2.0
/// @file QtUIMainWindowImpl.h
/// @brief The main window's widgets and state, and the dock title bars, icons
///        and watchers they use. Private to the QtUIMainWindow*.cpp files.

#pragma once

#include "SagaEditorQt/QtUIMainWindow.h"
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

namespace SagaEditor::QtUIMainWindowDetail
{

/// The project's name from a window title such as "Saga — Blockout •". The
/// dot marks unsaved changes, which the Saved button shows instead.
inline QString ProjectNameFromTitle(QString title)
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

/// Keeps the status row in view when the pointer rests on a widget with a
/// status tip: the tip goes into the row's message instead of covering the
/// whole bar, and the message comes back when the pointer leaves.
class StatusTipWatcher final : public QObject
{
public:
    StatusTipWatcher(QObject* parent, std::function<void(const QString&)> show)
        : QObject(parent), show_(std::move(show))
    {
    }

    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (event->type() == QEvent::StatusTip)
        {
            show_(static_cast<QStatusTipEvent*>(event)->tip());
            return true;
        }
        return QObject::eventFilter(watched, event);
    }

private:
    std::function<void(const QString&)> show_;
};

/// The height of a panel's first row: the title bars here, the Kit's
/// sections and the bar over the scene, so one line runs across the editor.
constexpr int kPanelHeaderHeight = 38;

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
        return collapsed_ ? QSize(0, 0) : QSize(QWidget::sizeHint().width(), kPanelHeaderHeight);
    }
    [[nodiscard]] QSize minimumSizeHint() const override
    {
        return collapsed_ ? QSize(0, 0) : QSize(QWidget::minimumSizeHint().width(), kPanelHeaderHeight);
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

} // namespace SagaEditor::QtUIMainWindowDetail

namespace SagaEditor
{
using namespace QtUIMainWindowDetail;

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
    QPointer<GameExportDialog> exportDialog;
    QStackedWidget* centralStack = nullptr;
    bool ownsWindow = true;
    QWidget* centralWidget = nullptr;
    std::string centralPanelId;

    /// panelId → QDockWidget* (non-owning; Qt parent is the main window).
    std::unordered_map<std::string, QDockWidget*> dockMap;
    std::unordered_map<std::string, QWidget*>     widgetMap;
    CommandCallback                               onCommand;
    std::function<void()>                         onFeedback;
    WorkflowStateCallback                         onWorkflowStatePoll;
    QToolBar*                                     mainToolbar = nullptr;
    QObject*                                      editorContext = nullptr;
    QObject*                                      commandContext = nullptr;
    QTimer*                                       dockChromeTimer = nullptr;
    QFrame*                                       toast = nullptr;
    QLabel*                                       toastText = nullptr;
    QTimer*                                       toastTimer = nullptr;
    std::unordered_map<std::string, std::vector<QAction*>> commandActions;
    QAction* playAction = nullptr; ///< The primary toolbar button: Play, or Stop while playing.
    QIcon playIcon;
    QIcon stopIcon;
    bool playActive = false;
    QString playUnavailable;
    /// The header's parts: the project button, the Saved state, the arrow
    /// beside Play, and the point where the commands start.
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
    /// The message the editor set, shown again once a hovered tip goes.
    QString statusText;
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
        window->installEventFilter(new StatusTipWatcher(statusRow, [this](const QString& tip)
        { ShowStatusText(tip.isEmpty() ? statusText : tip); }));
    }

    /// One line in the row's message: a long list of keys gives way to the
    /// state and the hint beside it, and stays whole in the tooltip.
    void ShowStatusText(QString text)
    {
        text.replace(QStringLiteral(" | "), QStringLiteral("  \u00B7  "));
        const int room = std::max(statusMessage->width(), 120);
        statusMessage->setText(statusMessage->fontMetrics().elidedText(text, Qt::ElideRight, room));
        statusMessage->setToolTip(text);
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
        playAction->setToolTip(playActive ? QStringLiteral("Stop the game")
                               : playUnavailable.isEmpty() ? QStringLiteral("Play the game") : playUnavailable);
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
        // A replaced toolbar can live until the next event loop turn. Retire
        // its command identity and shortcut as soon as dispatch is disconnected.
        QObject::connect(commandContext, &QObject::destroyed, action, [action]
        {
            action->setEnabled(false);
            action->setShortcut(QKeySequence{});
            action->setData(QVariant{});
        });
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

    ~Impl()
    {
        delete exportDialog.data();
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

} // namespace SagaEditor
