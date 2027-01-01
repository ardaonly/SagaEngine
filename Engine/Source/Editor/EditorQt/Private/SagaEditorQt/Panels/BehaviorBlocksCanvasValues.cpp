// SPDX-License-Identifier: MPL-2.0
/// @file BehaviorBlocksCanvasValues.cpp
/// @brief The block canvas: zoom, scrolling near the edges and the value panel.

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
#include <QDoubleSpinBox>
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
#include <QSlider>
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

/// "openingDistance" or "opening_distance" reads as "Opening distance".
QString Humanize(const std::string& name)
{
    QString out;
    for (std::size_t at = 0; at < name.size(); ++at)
    {
        const QChar letter = QChar::fromLatin1(name[at]);
        if (letter == QLatin1Char('_')) { if (!out.endsWith(QLatin1Char(' '))) out += QLatin1Char(' '); continue; }
        if (at > 0 && letter.isUpper() && !out.endsWith(QLatin1Char(' '))) out += QLatin1Char(' ');
        out += out.isEmpty() ? letter.toUpper() : letter.toLower();
    }
    return out.trimmed();
}

constexpr double kPi = 3.14159265358979323846;

/// The top of a slider: a round number about twice the value, at least `least`.
double RoundAbove(double value, double least)
{
    const double wanted = std::max(least, std::abs(value) * 2.0);
    const double power = std::pow(10.0, std::floor(std::log10(wanted)));
    for (const double step : {1.0, 2.0, 5.0, 10.0})
        if (step * power >= wanted) return step * power;
    return 10.0 * power;
}

QString WithUnit(double value, int decimals, const QString& unit)
{
    const auto number = QString::number(value, 'f', decimals);
    if (unit.isEmpty()) return number;
    return unit == DegreeSign() || unit == QLatin1String("%") ? number + unit : number + QLatin1Char(' ') + unit;
}

/// Where a turn ends, as a direction dial: drawn from above in 3D and on the
/// screen in 2D. 0 points up the dial; a positive angle turns to the left,
/// as the engine turns around its up axis. Drag the hand to set it; the
/// hand snaps to 15 degrees unless Shift is held.
class AngleDial final : public QWidget
{
public:
    AngleDial(QWidget* parent, QColor accent, QColor grid, QColor ink)
        : QWidget(parent), accent_(std::move(accent)), grid_(std::move(grid)), ink_(std::move(ink))
    {
        setObjectName(QStringLiteral("SagaBlocksValueDial"));
        setFixedSize(176, 176);
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::StrongFocus);
        setAccessibleName(QStringLiteral("Angle dial"));
    }

    void SetAngle(double degrees)
    {
        angle_ = degrees;
        update();
    }
    [[nodiscard]] double Angle() const noexcept { return angle_; }
    std::function<void(double)> changed;
    std::function<void(double)> released;

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QPointF center(width() / 2.0, height() / 2.0);
        const double radius = width() / 2.0 - 18;
        painter.setPen(QPen(grid_, 1));
        for (int line = 8; line < width(); line += 20)
        {
            painter.drawLine(QPointF(line, 0), QPointF(line, height()));
            painter.drawLine(QPointF(0, line), QPointF(width(), line));
        }
        painter.setPen(QPen(grid_.darker(130), 1, Qt::DashLine));
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(center, radius, radius);
        // Where the object faces now, then where the turn takes it.
        const auto direction = [&center](double degrees, double length)
        {
            const double turn = degrees * kPi / 180.0;
            return center + QPointF(-std::sin(turn) * length, -std::cos(turn) * length);
        };
        const auto arrowHead = [&painter](QPointF tip, QPointF from, const QColor& color)
        {
            const QPointF along = tip - from;
            const double length = std::hypot(along.x(), along.y());
            if (length < 1) return;
            const QPointF unit = along / length;
            const QPointF side(-unit.y(), unit.x());
            QPolygonF head;
            head << tip << tip - unit * 9 + side * 5 << tip - unit * 9 - side * 5;
            painter.setPen(Qt::NoPen);
            painter.setBrush(color);
            painter.drawPolygon(head);
        };
        painter.setPen(QPen(ink_.lighter(160), 2));
        painter.drawLine(center, direction(0, radius - 6));
        arrowHead(direction(0, radius - 2), center, ink_.lighter(160));
        const double sweep = std::fmod(angle_, 360.0);
        if (std::abs(sweep) > 0.5)
        {
            painter.setPen(QPen(accent_, 2));
            painter.setBrush(Qt::NoBrush);
            const double arc = radius * 0.62;
            painter.drawArc(QRectF(center.x() - arc, center.y() - arc, arc * 2, arc * 2), 90 * 16,
                            static_cast<int>(std::lround(sweep * 16)));
            const QPointF end = direction(sweep, arc);
            const QPointF before = direction(sweep - (sweep > 0 ? 8 : -8), arc);
            arrowHead(end, before, accent_);
        }
        painter.setPen(QPen(accent_, 2.5));
        painter.drawLine(center, direction(angle_, radius - 6));
        arrowHead(direction(angle_, radius - 1), center, accent_);
        // The object: a square with a mark on the side it faces.
        painter.save();
        painter.translate(center);
        painter.rotate(-angle_);
        painter.setPen(QPen(accent_, 1.5));
        painter.setBrush(palette().color(QPalette::Base));
        painter.drawRect(QRectF(-11, -11, 22, 22));
        painter.fillRect(QRectF(-6, -11, 12, 3), accent_);
        painter.restore();
    }

    void mousePressEvent(QMouseEvent* event) override { Track(event); }
    void mouseMoveEvent(QMouseEvent* event) override
    {
        if (event->buttons() & Qt::LeftButton) Track(event);
    }
    void mouseReleaseEvent(QMouseEvent*) override
    {
        if (released) released(angle_);
    }
    void keyPressEvent(QKeyEvent* event) override
    {
        const double step = event->modifiers() & Qt::ShiftModifier ? 1.0 : 15.0;
        if (event->key() == Qt::Key_Left || event->key() == Qt::Key_Up) Step(step);
        else if (event->key() == Qt::Key_Right || event->key() == Qt::Key_Down) Step(-step);
        else QWidget::keyPressEvent(event);
    }

private:
    void Track(QMouseEvent* event)
    {
        const QPointF from = event->position() - QPointF(width() / 2.0, height() / 2.0);
        if (std::hypot(from.x(), from.y()) < 4) return;
        double degrees = std::atan2(-from.x(), -from.y()) * 180.0 / kPi;
        if (!(event->modifiers() & Qt::ShiftModifier)) degrees = std::round(degrees / 15.0) * 15.0;
        if (degrees <= -180.0) degrees += 360.0;
        if (degrees == angle_) return;
        SetAngle(degrees);
        if (changed) changed(degrees);
    }
    void Step(double by)
    {
        double degrees = angle_ + by;
        if (degrees > 180.0) degrees -= 360.0;
        if (degrees <= -180.0) degrees += 360.0;
        SetAngle(degrees);
        if (changed) changed(degrees);
        if (released) released(degrees);
    }

    QColor accent_;
    QColor grid_;
    QColor ink_;
    double angle_ = 0;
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

void BehaviorBlocksCanvas::SetValuePanelEnabled(bool enabled)
{
    valuePanelEnabled_ = enabled;
    if (!enabled) HideValuePanel();
}

void BehaviorBlocksCanvas::SetSceneTwoDimensional(bool twoDimensional)
{
    if (twoD_ == twoDimensional) return;
    twoD_ = twoDimensional;
    if (valuePanel_ && valuePanel_->isVisible()) ShowValuePanel(valueOwner_, valueSlot_);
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
        HideValuePanel();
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
        PlaceValuePanel();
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
            if (line->property("sagaValuePanel").toBool()) ShowValuePanel(codeSlotOwner_, codeSlotIndex_);
            else HideValuePanel();
        }
    return QWidget::eventFilter(watched, event);
}

void BehaviorBlocksCanvas::ShowValuePanel(const std::string& ownerId, int slot)
{
    const Measure measure = valuePanelEnabled_ ? SlotMeasure(projection_, ownerId, slot) : Measure{};
    auto* line = events_->findChild<QLineEdit*>(
        QString::fromStdString("saga.blocks.slot." + ownerId + "." + std::to_string(slot)));
    if (measure.kind == Measure::None || !line)
    {
        HideValuePanel();
        return;
    }
    // A float literal keeps its f; a value written as C# has no panel.
    QString text = line->text().trimmed();
    QString suffix;
    if (text.endsWith(QLatin1Char('f'), Qt::CaseInsensitive) || text.endsWith(QLatin1Char('d'), Qt::CaseInsensitive))
    {
        suffix = text.right(1);
        text.chop(1);
    }
    bool number = false;
    const double value = text.toDouble(&number);
    if (!number)
    {
        HideValuePanel();
        return;
    }
    // The panel's title is what the block does ("Face direction"), or the variable's name.
    QString title;
    QString note;
    if (const auto* block = FindBehaviorBlock(projection_, ownerId))
    {
        QStringList before;
        for (const auto& token : block->words)
        {
            if (token.kind == "slot" && token.slot == slot) break;
            if (token.kind == "w" || token.kind == "kw" || token.kind == "choice")
                before << QString::fromStdString(token.text).trimmed();
        }
        title = before.join(QLatin1Char(' ')).trimmed();
        if (!title.isEmpty()) title[0] = title[0].toUpper();
        for (const auto& entry : projection_.palette)
            if (entry.templateId == block->templateId) { note = QString::fromStdString(entry.description); break; }
    }
    else
    {
        for (const auto& type : projection_.behaviors)
            for (const auto& variable : type.variables)
                if (variable.id == ownerId) title = Humanize(variable.name);
        note = QStringLiteral("Where it starts when the game begins.");
    }
    if (title.isEmpty()) title = measure.label;

    const int dot = text.indexOf(QLatin1Char('.'));
    int decimals = dot < 0 ? 0 : std::min(3, static_cast<int>(text.size()) - dot - 1);
    double bottom = 0;
    double top = 10;
    switch (measure.kind)
    {
    case Measure::Angle: bottom = -180; top = 180; break;
    case Measure::Percent: top = std::max(200.0, RoundAbove(value, 200)); break;
    case Measure::Amount:
        if (value >= 0 && value <= 1) { top = 1; decimals = std::max(decimals, 2); }
        else top = RoundAbove(value, 10);
        break;
    case Measure::Count: bottom = 1; top = RoundAbove(value, 10); decimals = 0; break;
    default: top = RoundAbove(value, 10); break;
    }
    if (value < bottom) bottom = measure.kind == Measure::Angle ? bottom : -top;

    valueOwner_ = ownerId;
    valueSlot_ = slot;
    auto* viewport = eventsScroll_->viewport();
    if (!valuePanel_)
    {
        valuePanel_ = new QFrame(viewport);
        valuePanel_->setObjectName(QStringLiteral("SagaBlocksValuePanel"));
        valuePanel_->setFixedWidth(272);
        valueLink_ = new QWidget(viewport);
        valueLink_->setObjectName(QStringLiteral("SagaBlocksValueLink"));
        valueLink_->setAttribute(Qt::WA_StyledBackground);
        valueLink_->setAttribute(Qt::WA_TransparentForMouseEvents);
    }
    if (auto* old = valuePanel_->layout())
    {
        ClearLayout(old);
        delete old;
    }
    const auto chrome = ChromeFor(theme_);
    valuePanel_->setStyleSheet(QStringLiteral(
        "QFrame#SagaBlocksValuePanel { background: %1; border: 1px solid %2; border-left: 3px solid %3; }"
        " QLabel { color: %4; background: transparent; border: none; }"
        " QLabel#SagaBlocksValueNote, QLabel#SagaBlocksValueEnd, QLabel#SagaBlocksValueCaption { color: %5; }"
        " QDoubleSpinBox { background: %1; color: %4; border: 1px solid %3; padding: 4px 6px; }"
        " QSlider::groove:horizontal { height: 2px; background: %2; }"
        " QSlider::sub-page:horizontal { background: %3; }"
        " QSlider::handle:horizontal { width: 8px; height: 16px; margin: -7px 0; background: %1; border: 2px solid %3; }"
        " QToolButton { color: %5; border: none; background: transparent; }"
        " QToolButton#SagaBlocksValuePreset { color: %4; border: 1px solid %2; padding: 2px 6px; font-family: monospace; }"
        " QToolButton#SagaBlocksValuePreset:hover { border-color: %3; }")
        .arg(chrome.panel.name(), chrome.border.name(), chrome.accent.name(), chrome.text.name(), chrome.muted.name()));
    valueLink_->setStyleSheet(QStringLiteral("background: %1;").arg(chrome.accent.name()));
    auto* column = new QVBoxLayout(valuePanel_);
    column->setContentsMargins(16, 14, 12, 14);
    column->setSpacing(8);
    auto* head = new QHBoxLayout;
    auto* name = new QLabel(title, valuePanel_);
    name->setObjectName(QStringLiteral("SagaBlocksValueTitle"));
    name->setFont(SansFont(14, 600));
    name->setWordWrap(true);
    head->addWidget(name, 1);
    auto* close = new QToolButton(valuePanel_);
    close->setObjectName(QStringLiteral("SagaBlocksValueClose"));
    close->setText(QStringLiteral("x"));
    close->setIcon(MakeEditorIcon(EditorIcon::Close, EditorIconSurface::Theme, EditorIconColor::Mono));
    close->setToolTip(QStringLiteral("Close"));
    head->addWidget(close, 0, Qt::AlignTop);
    column->addLayout(head);
    if (!note.isEmpty())
    {
        auto* about = new QLabel(note, valuePanel_);
        about->setObjectName(QStringLiteral("SagaBlocksValueNote"));
        about->setFont(SansFont(12, 400));
        about->setWordWrap(true);
        column->addWidget(about);
    }

    AngleDial* dial = nullptr;
    if (measure.kind == Measure::Angle)
    {
        dial = new AngleDial(valuePanel_, chrome.accent, chrome.dots.isValid() ? chrome.dots : chrome.border,
                             chrome.text);
        dial->SetAngle(value);
        column->addWidget(dial, 0, Qt::AlignHCenter);
        auto* caption = new QLabel(twoD_ ? QStringLiteral("As on the screen. A positive angle turns to the left.")
                                         : QStringLiteral("Seen from above. A positive angle turns to the left."),
                                   valuePanel_);
        caption->setObjectName(QStringLiteral("SagaBlocksValueCaption"));
        caption->setFont(SansFont(11, 400));
        caption->setWordWrap(true);
        column->addWidget(caption);
    }
    auto* field = new QHBoxLayout;
    auto* label = new QLabel(measure.label, valuePanel_);
    label->setObjectName(QStringLiteral("SagaBlocksValueLabel"));
    label->setFont(SansFont(12, 600));
    field->addWidget(label);
    field->addStretch(1);
    auto* box = new QDoubleSpinBox(valuePanel_);
    box->setObjectName(QStringLiteral("SagaBlocksValueBox"));
    box->setDecimals(decimals);
    box->setRange(-1e9, 1e9);
    box->setSingleStep(measure.kind == Measure::Angle ? 15.0 : decimals > 0 ? std::pow(10.0, -decimals) : 1.0);
    if (!measure.unit.isEmpty())
        box->setSuffix(measure.unit == DegreeSign() || measure.unit == QLatin1String("%") ? measure.unit
                                                                                         : QLatin1Char(' ') + measure.unit);
    box->setValue(value);
    box->setButtonSymbols(QAbstractSpinBox::NoButtons);
    box->setFixedWidth(116);
    field->addWidget(box);
    column->addLayout(field);

    // The block shows the new number at once; the C# changes when the creator lets go.
    auto last = std::make_shared<QString>(line->text());
    const auto show = [this, ownerId, slot, decimals, suffix](double next)
    {
        if (auto* target = events_->findChild<QLineEdit*>(
                QString::fromStdString("saga.blocks.slot." + ownerId + "." + std::to_string(slot))))
            target->setText(QString::number(next, 'f', decimals) + suffix);
    };
    const auto commit = [this, ownerId, slot, decimals, suffix, last](double next)
    {
        const auto written = QString::number(next, 'f', decimals) + suffix;
        if (written == *last) return;
        *last = written;
        QTimer::singleShot(0, this, [this, ownerId, slot, written]
        { (void)Apply({.kind = "setSlot", .blockId = ownerId, .value = written.toStdString(), .slot = slot}); });
    };

    if (dial)
    {
        // The turns people reach for most, one press each.
        auto* presets = new QHBoxLayout;
        presets->setSpacing(4);
        for (const int preset : {-90, 0, 90, 180})
        {
            auto* button = new QToolButton(valuePanel_);
            button->setObjectName(QStringLiteral("SagaBlocksValuePreset"));
            button->setText(QString::number(preset) + DegreeSign());
            button->setProperty("sagaPreset", preset);
            QObject::connect(button, &QToolButton::clicked, valuePanel_, [box, commit, preset]
            {
                box->setValue(preset);
                commit(preset);
            });
            presets->addWidget(button);
        }
        presets->addStretch(1);
        column->addLayout(presets);
        dial->changed = [box, show](double next)
        {
            {
                const QSignalBlocker blocker(box);
                box->setValue(next);
            }
            show(next);
        };
        dial->released = commit;
        QObject::connect(box, &QDoubleSpinBox::valueChanged, valuePanel_, [dial, show](double next)
        {
            dial->SetAngle(next);
            show(next);
        });
    }
    else
    {
        const double scale = std::pow(10.0, decimals);
        auto* slider = new QSlider(Qt::Horizontal, valuePanel_);
        slider->setObjectName(QStringLiteral("SagaBlocksValueSlider"));
        slider->setRange(static_cast<int>(std::lround(bottom * scale)), static_cast<int>(std::lround(top * scale)));
        slider->setValue(static_cast<int>(std::lround(value * scale)));
        column->addWidget(slider);
        auto* ends = new QHBoxLayout;
        for (const double end : {bottom, top})
        {
            auto* endLabel = new QLabel(WithUnit(end, measure.kind == Measure::Amount ? decimals : 0, measure.unit),
                                        valuePanel_);
            endLabel->setObjectName(QStringLiteral("SagaBlocksValueEnd"));
            endLabel->setFont(MonoFont(11));
            ends->addWidget(endLabel);
            if (end == bottom) ends->addStretch(1);
        }
        column->addLayout(ends);
        QObject::connect(box, &QDoubleSpinBox::valueChanged, valuePanel_, [slider, scale, show](double next)
        {
            const QSignalBlocker blocker(slider);
            slider->setValue(static_cast<int>(std::lround(next * scale)));
            show(next);
        });
        QObject::connect(slider, &QSlider::valueChanged, valuePanel_, [box, slider, scale, show, commit](int step)
        {
            const double next = step / scale;
            {
                const QSignalBlocker blocker(box);
                box->setValue(next);
            }
            show(next);
            if (!slider->isSliderDown()) commit(next);
        });
        QObject::connect(slider, &QSlider::sliderReleased, valuePanel_, [slider, scale, commit]
        { commit(slider->value() / scale); });
    }
    QObject::connect(box, &QDoubleSpinBox::editingFinished, valuePanel_, [box, commit] { commit(box->value()); });
    QObject::connect(close, &QToolButton::clicked, this, [this] { HideValuePanel(); });
    valuePanel_->show();
    valueLink_->show();
    PlaceValuePanel();
}

void BehaviorBlocksCanvas::PlaceValuePanel()
{
    if (!valuePanel_ || valueOwner_.empty()) return;
    auto* line = events_->findChild<QLineEdit*>(
        QString::fromStdString("saga.blocks.slot." + valueOwner_ + "." + std::to_string(valueSlot_)));
    if (!line || !line->isVisible())
    {
        HideValuePanel();
        return;
    }
    auto* viewport = eventsScroll_->viewport();
    QWidget* box = line->parentWidget();
    // The panel stands to the right of the blocks, a line joining it to its number.
    QWidget* frame = box;
    while (frame->parentWidget() && frame->parentWidget() != events_ &&
           frame->property("blockId").toString().isEmpty())
        frame = frame->parentWidget();
    const QPoint slotAt = box->mapTo(viewport, QPoint(box->width(), box->height() / 2));
    const int blockRight = frame->mapTo(viewport, QPoint(frame->width(), 0)).x();
    // A wrapped note needs its height for the panel's fixed width.
    const int width = valuePanel_->width();
    auto* column = valuePanel_->layout();
    column->activate();
    valuePanel_->resize(width, column->hasHeightForWidth() ? column->heightForWidth(width)
                                                           : valuePanel_->sizeHint().height());
    const int x = std::clamp(blockRight + 64, 8, std::max(8, viewport->width() - width - 8));
    const int y = std::clamp(slotAt.y() - 40, 8, std::max(8, viewport->height() - valuePanel_->height() - 8));
    valuePanel_->move(x, y);
    const int linkLeft = std::max(slotAt.x(), blockRight);
    valueLink_->setGeometry(linkLeft, slotAt.y(), std::max(0, x - linkLeft), 1);
    valueLink_->setVisible(x > linkLeft);
    valueLink_->raise();
    valuePanel_->raise();
}

void BehaviorBlocksCanvas::HideValuePanel()
{
    valueOwner_.clear();
    valueSlot_ = -1;
    if (valuePanel_) valuePanel_->hide();
    if (valueLink_) valueLink_->hide();
}

} // namespace SagaEditor
