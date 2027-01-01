// SPDX-License-Identifier: MPL-2.0
/// @file BehaviorBlocksCanvasValues.cpp
/// @brief The block canvas: zoom, and scrolling near the edges.

#include "SagaEditorQt/Panels/BehaviorBlocksCanvas.h"
#include "SagaEditorQt/Panels/BehaviorBlocksCanvasLook.h"
#include "SagaEditorQt/Panels/BehaviorBlocksCanvasWidgets.h"

#include "SagaEditorQt/EditorIcons.h"
#include "SagaEditorQt/Style/CSharpHighlighter.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QCompleter>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDropEvent>
#include <QCursor>
#include <QFrame>
#include <QGraphicsOpacityEffect>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>
#include <QSet>
#include <QShortcut>
#include <QSplitter>
#include <QSyntaxHighlighter>
#include <QTextBlock>
#include <QTextEdit>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <tuple>
#include <vector>
namespace SagaEditor
{
using namespace BehaviorBlocksCanvasDetail;

namespace
{
constexpr double kZoomSmallest = 0.5;
constexpr double kZoomLargest = 1.5;

/// A picture of the view laid over it while the wheel zooms: it grows or
/// shrinks around the pointer at once, and the blocks are built at their
/// new size once the wheel rests.
class ZoomPicture final : public QWidget
{
public:
    ZoomPicture(QWidget* view, QPixmap picture, QColor fill, QPoint around)
        : QWidget(view), picture_(std::move(picture)), fill_(std::move(fill)), around_(around)
    {
        setObjectName(QStringLiteral("SagaBlocksZoomPicture"));
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setGeometry(view->rect());
        show();
    }
    void SetScale(double scale)
    {
        scale_ = scale;
        update();
    }
    [[nodiscard]] double Scale() const noexcept { return scale_; }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.fillRect(rect(), fill_);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.translate(around_);
        painter.scale(scale_, scale_);
        painter.translate(-around_);
        painter.drawPixmap(QPoint(0, 0), picture_);
    }

private:
    QPixmap picture_;
    QColor fill_;
    QPoint around_;
    double scale_ = 1.0;
};
} // namespace

void BehaviorBlocksCanvas::ScrollNearEdges(std::function<void(QPoint)> follow)
{
    edgeFollow_ = std::move(follow);
    if (!edgeScroll_)
    {
        edgeScroll_ = new QTimer(this);
        edgeScroll_->setInterval(16);
        QObject::connect(edgeScroll_, &QTimer::timeout, this, [this]
        {
            const auto went = ScrollBy(*eventsScroll_, EdgeStep(*eventsScroll_, QCursor::pos()));
            // The stack in the hand goes along, so it stays under the pointer.
            if (!went.isNull() && edgeFollow_) edgeFollow_(went);
        });
    }
    if (!edgeScroll_->isActive()) edgeScroll_->start();
}

void BehaviorBlocksCanvas::StopScrollingNearEdges()
{
    if (edgeScroll_) edgeScroll_->stop();
    edgeFollow_ = {};
}

void BehaviorBlocksCanvas::SetZoom(double zoom)
{
    const auto* viewport = eventsScroll_->viewport();
    ZoomAt(zoom, QPoint(viewport->width() / 2, viewport->height() / 2));
}

void BehaviorBlocksCanvas::ZoomPreview(double zoom, QPoint at)
{
    zoom = std::clamp(std::round(zoom * 10.0) / 10.0, kZoomSmallest, kZoomLargest);
    if (std::abs(zoom - zoom_) < 0.001) return;
    if (!zoomRest_)
    {
        zoomRest_ = new QTimer(this);
        zoomRest_->setSingleShot(true);
        zoomRest_->setInterval(140);
        QObject::connect(zoomRest_, &QTimer::timeout, this, [this] { SettleZoom(); });
    }
    if (!zoomPicture_)
    {
        // The point of the canvas under the pointer, at the size the picture is taken at.
        auto* view = eventsScroll_->viewport();
        zoomAnchor_ = std::make_pair(QPointF((eventsScroll_->horizontalScrollBar()->value() + at.x()) / zoom_,
            (eventsScroll_->verticalScrollBar()->value() + at.y()) / zoom_), at);
        pictureZoom_ = zoom_;
        zoomPicture_ = new ZoomPicture(view, view->grab(), static_cast<DotCanvas*>(events_)->Fill(), at);
        zoomBar_->raise();
    }
    zoom_ = zoom;
    zoomLabel_->setText(QStringLiteral("%1%").arg(static_cast<int>(std::lround(zoom_ * 100))));
    static_cast<ZoomPicture*>(zoomPicture_)->SetScale(zoom_ / pictureZoom_);
    zoomRest_->start();
}

void BehaviorBlocksCanvas::SettleZoom()
{
    if (!zoomPicture_) return;
    if (zoomRest_) zoomRest_->stop();
    // Back where the wheel started: nothing to build, the picture just goes.
    if (std::abs(zoom_ - pictureZoom_) < 0.001)
    {
        zoomAnchor_.reset();
        zoomPicture_->hide();
        zoomPicture_->deleteLater();
        zoomPicture_ = nullptr;
        return;
    }
    Rebuild();
}

void BehaviorBlocksCanvas::ZoomAt(double zoom, QPoint at)
{
    // A wheel zoom still settling is finished first, from where it went.
    if (zoomPicture_) SettleZoom();
    zoom = std::clamp(std::round(zoom * 10.0) / 10.0, kZoomSmallest, kZoomLargest);
    if (std::abs(zoom - zoom_) < 0.001) return;
    // The point of the canvas under the pointer stays under it.
    const QPointF content((eventsScroll_->horizontalScrollBar()->value() + at.x()) / zoom_,
        (eventsScroll_->verticalScrollBar()->value() + at.y()) / zoom_);
    zoom_ = zoom;
    zoomAnchor_ = std::make_pair(content, at);
    zoomLabel_->setText(QStringLiteral("%1%").arg(static_cast<int>(std::lround(zoom_ * 100))));
    Rebuild();
}

void BehaviorBlocksCanvas::PlaceZoomBar()
{
    if (!zoomBar_) return;
    const auto area = eventsScroll_->viewport()->geometry();
    zoomBar_->adjustSize();
    zoomBar_->move(area.right() - zoomBar_->width() - 12, area.bottom() - zoomBar_->height() - 12);
    zoomBar_->raise();
}

bool BehaviorBlocksCanvas::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::Resize && watched == eventsScroll_->viewport())
    {
        PlaceZoomBar();
        // Room past the last stack: about a view's worth, so there is
        // always somewhere to put a stack and something to scroll to.
        const auto size = eventsScroll_->viewport()->size();
        static_cast<FreeStackLayout*>(eventsLayout_)->SetRoom(QSize(size.width() * 2 / 3, size.height() * 2 / 3));
    }
    if (event->type() == QEvent::Wheel && watched == eventsScroll_->viewport())
    {
        auto* wheel = static_cast<QWheelEvent*>(event);
        const auto delta = wheel->angleDelta();
        if (wheel->modifiers() & Qt::ControlModifier)
        {
            // A wheel notch is a step; a touchpad's small turns add up to one.
            wheelTurn_ += delta.y();
            const int steps = wheelTurn_ / QWheelEvent::DefaultDeltasPerStep;
            wheelTurn_ %= QWheelEvent::DefaultDeltasPerStep;
            if (steps != 0) ZoomPreview(zoom_ + steps * kZoomStep, wheel->position().toPoint());
            return true;
        }
        if ((wheel->modifiers() & Qt::ShiftModifier) && delta.y() != 0)
        {
            auto* across = eventsScroll_->horizontalScrollBar();
            across->setValue(across->value() - delta.y());
            return true;
        }
    }
    if (event->type() == QEvent::FocusIn)
        if (auto* line = qobject_cast<QLineEdit*>(watched); line && line->property("sagaValueSlot").isValid())
        {
            const auto owner = line->property("sagaValueOwner").toString().toStdString();
            // Typing in a block's box chooses the block, and its value is boxed in the C#.
            if (owner != selected_) Select(owner);
            codeSlotOwner_ = owner;
            codeSlotIndex_ = line->property("sagaValueSlot").toInt();
            ShowCodeLines();
        }
    return QWidget::eventFilter(watched, event);
}

} // namespace SagaEditor
