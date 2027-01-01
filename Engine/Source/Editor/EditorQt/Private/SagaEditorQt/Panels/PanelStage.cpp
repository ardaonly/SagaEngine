// SPDX-License-Identifier: MPL-2.0
/// @file PanelStage.cpp
/// @brief A panel's content over the editor window or full screen, and the
///        strip that makes its zone taller.

#include "SagaEditorQt/Panels/PanelStage.h"
#include "SagaEditorQt/EditorIcons.h"
#include "SagaEditorQt/EditorStyle.h"
#include <QFrame>

#include <QApplication>
#include <QDockWidget>
#include <QEvent>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMainWindow>
#include <QMenuBar>
#include <QMouseEvent>
#include <QPushButton>
#include <QStatusBar>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace SagaEditor
{
namespace
{
/// The shortest the zone under the scene gets from a drag: the strip and a
/// few lines of code.
constexpr int kShortestZone = 120;
constexpr int kGripHeight = 6;
} // namespace

// ─── PanelStage ─────────────────────────────────────────────────────────────

PanelStage::PanelStage(QWidget* holder, QVBoxLayout* holderLayout, QWidget* content,
                       const QString& name)
    : QObject(content), holder_(holder), holderLayout_(holderLayout), content_(content), name_(name)
{
    placeholder_ = new QWidget(holder_);
    placeholder_->setObjectName(QStringLiteral("PanelStagePlaceholder"));
    auto* row = new QHBoxLayout(placeholder_);
    row->setContentsMargins(16, 12, 16, 12);
    row->setSpacing(12);
    placeholderText_ = new QLabel(placeholder_);
    placeholderText_->setObjectName(QStringLiteral("PanelStagePlaceholderText"));
    placeholderText_->setWordWrap(true);
    auto* back = new QPushButton(QStringLiteral("Bring it back"), placeholder_);
    back->setObjectName(QStringLiteral("PanelStageBringBack"));
    row->addWidget(placeholderText_, 1, Qt::AlignTop);
    row->addWidget(back, 0, Qt::AlignTop);
    placeholder_->setVisible(false);
    holderLayout_->addWidget(placeholder_, 1);
    QObject::connect(back, &QPushButton::clicked, this, [this] { Show(Mode::Docked); });
    holder_->installEventFilter(this);
}

PanelStage::~PanelStage()
{
    if (qApp) qApp->removeEventFilter(this);
    if (coveredWindow_) coveredWindow_->removeEventFilter(this);
    // The panel went while it was away: nothing may stay covering the editor.
    if (stage_)
    {
        stage_->hide();
        stage_->deleteLater();
    }
}

void PanelStage::Toggle(Mode mode)
{
    Show(mode_ == mode ? Mode::Docked : mode);
}

QWidget* PanelStage::EditorWindow() const
{
    // The window the dock sits in. A panel shown on its own is its own
    // window and has nothing to cover.
    QWidget* window = holder_->window();
    return window == holder_ ? nullptr : window;
}

void PanelStage::Show(Mode mode)
{
    if (mode == mode_) return;
    if (mode == Mode::Docked)
    {
        ReturnToDock();
        return;
    }
    QWidget* editorWindow = EditorWindow();
    if (mode == Mode::Expanded && !editorWindow) return;

    // From one stage to the other goes through the dock, so the content
    // never sits in two places.
    QWidget* focus = QApplication::focusWidget();
    const QPointer<QWidget> keptFocus = focus && content_->isAncestorOf(focus) ? focus
                                                                                : focusBefore_.data();
    if (mode_ != Mode::Docked) ReturnToDock();
    focusBefore_ = keptFocus;

    QWidget* stage = nullptr;
    if (mode == Mode::Expanded)
    {
        stage = new QWidget(editorWindow);
        coveredWindow_ = editorWindow;
        editorWindow->installEventFilter(this);
    }
    else
    {
        // Its own window, owned by the editor window so it closes with it.
        stage = new QWidget(editorWindow ? editorWindow : holder_, Qt::Window);
        stage->setWindowTitle(name_);
        stage->installEventFilter(this);
    }
    stage->setObjectName(QStringLiteral("PanelStage"));
    stage->setProperty("stageMode", mode == Mode::Expanded ? QStringLiteral("expanded")
                                                            : QStringLiteral("fullScreen"));
    stage->setAttribute(Qt::WA_StyledBackground, true);
    stage->setAutoFillBackground(true);
    auto* layout = new QVBoxLayout(stage);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(MakeHeader(stage, mode));

    contentIndex_ = std::max(0, holderLayout_->indexOf(content_));
    holderLayout_->removeWidget(content_);
    layout->addWidget(content_, 1);
    content_->show();
    placeholderText_->setText(mode == Mode::Expanded
        ? QStringLiteral("The %1 fills the editor window. Esc brings it back here.").arg(name_)
        : QStringLiteral("The %1 is open full screen. Esc brings it back here.").arg(name_));
    placeholder_->setVisible(true);
    stage_ = stage;
    mode_ = mode;
    swallowEscape_ = false;
    qApp->installEventFilter(this);

    if (mode == Mode::Expanded)
    {
        PlaceOverlay();
        stage->show();
        stage->raise();
    }
    else
    {
        // The screen bounds the stage. A wide header's minimum size must
        // not resize a full-screen window back to a normal window.
        layout->setSizeConstraint(QLayout::SetNoConstraint);
        stage->showFullScreen();
        stage->raise();
        stage->activateWindow();
    }
    if (focusBefore_) focusBefore_->setFocus(Qt::OtherFocusReason);
    else content_->setFocus(Qt::OtherFocusReason);
    if (onChanged) onChanged(mode_);
}

void PanelStage::ReturnToDock()
{
    if (mode_ == Mode::Docked) return;
    QWidget* focus = QApplication::focusWidget();
    if (focus && content_->isAncestorOf(focus)) focusBefore_ = focus;
    qApp->removeEventFilter(this);
    if (coveredWindow_) coveredWindow_->removeEventFilter(this);
    coveredWindow_ = nullptr;
    QWidget* stage = stage_;
    stage_ = nullptr;
    if (stage)
    {
        stage->removeEventFilter(this);
        if (stage->layout()) stage->layout()->removeWidget(content_);
    }
    placeholder_->setVisible(false);
    holderLayout_->insertWidget(std::min(contentIndex_, holderLayout_->count()), content_, 1);
    content_->show();
    if (stage)
    {
        stage->hide();
        stage->deleteLater();
    }
    mode_ = Mode::Docked;
    swallowEscape_ = false;
    if (holder_->isVisible())
    {
        if (QWidget* window = holder_->window()) window->activateWindow();
        if (focusBefore_ && focusBefore_->isVisible()) focusBefore_->setFocus(Qt::OtherFocusReason);
    }
    focusBefore_ = nullptr;
    if (onChanged) onChanged(mode_);
}

void PanelStage::SetDetail(const QString& detail)
{
    detail_ = detail;
    ShowDetail();
}

void PanelStage::ShowDetail()
{
    if (stageDetail_) stageDetail_->setText(detail_);
}

/// The bar over the content while it is away, as an editor's title bar:
/// the panel and its file on the left, the way out always in view on the
/// right, so leaving does not depend on knowing Esc.
QWidget* PanelStage::MakeHeader(QWidget* stage, Mode mode)
{
    auto* header = new QWidget(stage);
    header->setObjectName(QStringLiteral("PanelStageHeader"));
    header->setAttribute(Qt::WA_StyledBackground, true);
    header->setFixedHeight(44);
    auto* row = new QHBoxLayout(header);
    row->setContentsMargins(14, 0, 8, 0);
    row->setSpacing(6);
    // The Saga mark, as an app's own window shows its icon.
    auto* mark = new QLabel(header);
    mark->setObjectName(QStringLiteral("PanelStageMark"));
    mark->setPixmap(MakeSagaLogo(IsDarkTheme(), 20, mark->devicePixelRatioF()));
    row->addWidget(mark);
    row->addSpacing(4);
    auto* kicker = MakeKickerLabel(name_, header);
    kicker->setObjectName(QStringLiteral("PanelStageName"));
    row->addWidget(kicker);
    row->addSpacing(6);
    stageDetail_ = new QLabel(header);
    stageDetail_->setObjectName(QStringLiteral("PanelStageDetail"));
    row->addWidget(stageDetail_);
    ShowDetail();
    row->addStretch(1);
    if (addBarTools)
    {
        addBarTools(header, row);
        auto* gap = new QFrame(header);
        gap->setObjectName(QStringLiteral("PanelStageDivider"));
        gap->setFixedSize(1, 20);
        row->addSpacing(4);
        row->addWidget(gap);
        row->addSpacing(4);
    }

    const bool expanded = mode == Mode::Expanded;
    const auto tool = [header, row](const char* objectName, const QString& text, EditorIcon icon)
    {
        auto* button = new QToolButton(header);
        button->setObjectName(QString::fromLatin1(objectName));
        button->setText(text);
        button->setAutoRaise(true);
        button->setFocusPolicy(Qt::NoFocus);
        button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        BindThemedIcon(button, [button](const QIcon& drawn) { button->setIcon(drawn); }, icon,
                       EditorIconSurface::Theme, EditorIconColor::Mono, 16);
        row->addWidget(button);
        return button;
    };
    auto* other = tool("PanelStageSwitch", expanded ? QStringLiteral("Full screen") : QStringLiteral("Fill the window"),
                       expanded ? EditorIcon::FullScreen : EditorIcon::Expand);
    other->setToolTip(expanded ? QStringLiteral("Full screen (F11)") : QStringLiteral("Fill the editor window (Ctrl+F11)"));
    QObject::connect(other, &QToolButton::clicked, this, [this, expanded]
    {
        QTimer::singleShot(0, this, [this, expanded] { Show(expanded ? Mode::FullScreen : Mode::Expanded); });
    });

    auto* hint = new QLabel(QStringLiteral("Esc"), header);
    hint->setObjectName(QStringLiteral("PanelStageEscHint"));
    hint->setAlignment(Qt::AlignCenter);
    hint->setFixedHeight(20);
    row->addSpacing(6);
    row->addWidget(hint, 0, Qt::AlignVCenter);
    auto* exit = new QPushButton(expanded ? QStringLiteral("Back to the editor") : QStringLiteral("Exit full screen"), header);
    exit->setObjectName(QStringLiteral("PanelStageExit"));
    exit->setFocusPolicy(Qt::NoFocus);
    exit->setToolTip(QStringLiteral("Put the %1 back under the scene (Esc)").arg(name_));
    BindThemedIcon(exit, [exit](const QIcon& drawn) { exit->setIcon(drawn); },
                   expanded ? EditorIcon::Collapse : EditorIcon::ExitFullScreen,
                   EditorIconSurface::Theme, EditorIconColor::Mono, 16);
    row->addWidget(exit);
    QObject::connect(exit, &QPushButton::clicked, this, [this]
    { QTimer::singleShot(0, this, [this] { Show(Mode::Docked); }); });
    return header;
}

void PanelStage::PlaceOverlay()
{
    auto* window = coveredWindow_.data();
    if (!stage_ || !window) return;
    // Everything under the editor's header and above its status line: the
    // scene and the panels around it.
    QRect area = window->rect();
    if (auto* main = qobject_cast<QMainWindow*>(window))
    {
        if (QWidget* menu = main->menuWidget(); menu && menu->isVisible())
            area.setTop(std::max(area.top(), menu->geometry().bottom() + 1));
        for (QToolBar* bar : main->findChildren<QToolBar*>(QString(), Qt::FindDirectChildrenOnly))
            if (bar->isVisible() && !bar->isFloating() && main->toolBarArea(bar) == Qt::TopToolBarArea)
                area.setTop(std::max(area.top(), bar->geometry().bottom() + 1));
        if (QStatusBar* status = main->findChild<QStatusBar*>(QString(), Qt::FindDirectChildrenOnly);
            status && status->isVisible())
            area.setBottom(std::min(area.bottom(), status->geometry().top() - 1));
    }
    stage_->setGeometry(area);
}

bool PanelStage::EscapeIsOurs() const
{
    if (mode_ == Mode::Docked || !stage_) return false;
    // A menu, a list of suggestions or a dialog takes its own Esc.
    if (QApplication::activePopupWidget() || QApplication::activeModalWidget()) return false;
    QWidget* focus = QApplication::focusWidget();
    if (focus && !content_->isAncestorOf(focus) && focus != content_) return false;
    if (!focus && QApplication::activeWindow() != stage_->window()) return false;
    if (focus && keepsEscape && keepsEscape(focus)) return false;
    return true;
}

bool PanelStage::eventFilter(QObject* watched, QEvent* event)
{
    const QEvent::Type type = event->type();
    if (watched == holder_)
    {
        // Closing the panel while it fills the editor window brings it back,
        // so nothing is left covering the scene.
        if (type == QEvent::Hide && mode_ == Mode::Expanded && !holder_->isVisible())
            QTimer::singleShot(0, this, [this] { if (!holder_->isVisible()) Show(Mode::Docked); });
        return false;
    }
    if (watched == coveredWindow_.data())
    {
        if (type == QEvent::Resize || type == QEvent::LayoutRequest) PlaceOverlay();
        return false;
    }
    if (stage_ && watched == stage_.data() && type == QEvent::Close)
    {
        // Closing the full-screen window puts the panel back, not away.
        event->ignore();
        QTimer::singleShot(0, this, [this] { Show(Mode::Docked); });
        return true;
    }
    if (type == QEvent::ShortcutOverride || type == QEvent::KeyPress || type == QEvent::KeyRelease)
    {
        auto* key = static_cast<QKeyEvent*>(event);
        if (key->key() != Qt::Key_Escape || key->modifiers() != Qt::NoModifier) return false;
        if (type == QEvent::ShortcutOverride)
        {
            if (swallowEscape_ || !EscapeIsOurs()) return false;
            // Taking the override keeps Esc from the panel's own shortcuts;
            // the press that follows brings the panel back.
            key->accept();
            swallowEscape_ = true;
            return true;
        }
        if (!swallowEscape_) return false;
        if (type == QEvent::KeyPress)
        {
            QTimer::singleShot(0, this, [this] { Show(Mode::Docked); });
            return true;
        }
        swallowEscape_ = false;
        return true;
    }
    return false;
}

// ─── PanelResizeGrip ────────────────────────────────────────────────────────

PanelResizeGrip::PanelResizeGrip(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("PanelResizeGrip"));
    setAttribute(Qt::WA_StyledBackground, true);
    setAttribute(Qt::WA_Hover, true);
    setCursor(Qt::SizeVerCursor);
    setToolTip(QStringLiteral("Drag to make this taller or shorter. Double-click to fill the editor."));
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    setFixedHeight(0);
}

QSize PanelResizeGrip::sizeHint() const
{
    return {0, height()};
}

QDockWidget* PanelResizeGrip::Dock() const
{
    for (QWidget* at = parentWidget(); at; at = at->parentWidget())
        if (auto* dock = qobject_cast<QDockWidget*>(at)) return dock;
    return nullptr;
}

void PanelResizeGrip::Follow()
{
    QDockWidget* dock = Dock();
    if (dock == followed_.data()) return;
    if (followed_) followed_->disconnect(this);
    followed_ = dock;
    if (!dock) return;
    QObject::connect(dock, &QDockWidget::topLevelChanged, this, [this](bool) { Refresh(); });
    QObject::connect(dock, &QDockWidget::dockLocationChanged, this,
                     [this](Qt::DockWidgetArea) { Refresh(); });
}

void PanelResizeGrip::Refresh()
{
    QDockWidget* dock = followed_.data();
    auto* main = dock ? qobject_cast<QMainWindow*>(dock->parentWidget()) : nullptr;
    // Only a zone above or under the scene grows from this edge.
    const bool works = main && !dock->isFloating() &&
                       (main->dockWidgetArea(dock) == Qt::BottomDockWidgetArea ||
                        main->dockWidgetArea(dock) == Qt::TopDockWidgetArea);
    setFixedHeight(works ? kGripHeight : 0);
}

void PanelResizeGrip::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    Follow();
    Refresh();
}

void PanelResizeGrip::DragBy(int deltaUp)
{
    Follow();
    QDockWidget* dock = followed_.data();
    auto* main = dock ? qobject_cast<QMainWindow*>(dock->parentWidget()) : nullptr;
    if (!main || dock->isFloating()) return;
    const int start = dragging_ ? startHeight_ : dock->height();
    const bool below = main->dockWidgetArea(dock) == Qt::BottomDockWidgetArea;
    const int wanted = start + (below ? deltaUp : -deltaUp);
    requested_ = std::max(kShortestZone, wanted);
    main->resizeDocks({dock}, {requested_}, Qt::Vertical);
}

void PanelResizeGrip::mousePressEvent(QMouseEvent* event)
{
    if (event->button() != Qt::LeftButton || height() == 0)
    {
        QWidget::mousePressEvent(event);
        return;
    }
    Follow();
    if (!followed_) return;
    dragging_ = true;
    pressY_ = static_cast<int>(event->globalPosition().y());
    startHeight_ = followed_->height();
    event->accept();
}

void PanelResizeGrip::mouseMoveEvent(QMouseEvent* event)
{
    if (!dragging_)
    {
        QWidget::mouseMoveEvent(event);
        return;
    }
    DragBy(pressY_ - static_cast<int>(event->globalPosition().y()));
    event->accept();
}

void PanelResizeGrip::mouseReleaseEvent(QMouseEvent* event)
{
    if (dragging_ && event->button() == Qt::LeftButton)
    {
        dragging_ = false;
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

void PanelResizeGrip::mouseDoubleClickEvent(QMouseEvent* event)
{
    dragging_ = false;
    if (onDoubleClick) onDoubleClick();
    event->accept();
}

} // namespace SagaEditor
