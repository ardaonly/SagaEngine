// SPDX-License-Identifier: MPL-2.0
#include "PaintCanvas.h"
#include "AssemblyDialog.h"
#include <QMessageBox>
#include "PaintDocument.h"
#include "CanvasWorkspace.h"
#include "SagaEditorQt/EditorIcons.h"

#include <QFrame>
#include <QGridLayout>
#include <QStyle>

#include <QAbstractButton>
#include <QApplication>
#include <QButtonGroup>
#include <QColorDialog>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QRegularExpression>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSlider>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace SagaEditor::Canvas
{
namespace
{
using namespace Paint;

struct State
{
    Marks marks;
    // Sorted in paint order, so a copy preserves the overlap of its parts.
    QList<int> chosen;
};

enum class Gesture { Idle, Draw, Move, Resize, Pan, Size, Box };

class Paper final : public QWidget
{
public:
    explicit Paper(QWidget* parent, Marks marks) : QWidget(parent), state{std::move(marks)}
    {
        setObjectName("PaintPaper");
        setAccessibleName("Drawing paper");
        setFocusPolicy(Qt::StrongFocus);
        setMouseTracking(true);
        setCursor(Qt::CrossCursor);
        setMinimumSize(160,160);
    }

    State state;
    Tool tool = Tool::Brush;
    QColor ink{"#27304b"};
    int size = 6, eraser = 22;
    bool showAlpha = false;
    double zoom = 1;
    QList<State> undo, redo;
    std::function<void()> changed, updatePreview;
    QString message;
    bool busy() const { return gesture != Gesture::Idle; }
    bool selected() const { return !state.chosen.isEmpty(); }
    bool single() const { return state.chosen.size() == 1; }
    Mark& mark() { return state.marks[state.chosen.first()]; }
    QColor color() { return selected() ? mark().color : ink; }
    int diameter() { return selected() ? mark().size : tool == Tool::Erase ? eraser : size; }
    bool showSize()
    {
        return selected() ? single() && !mark().filled() :
            tool == Tool::Brush || tool == Tool::Erase || tool == Tool::Line;
    }
    void refresh()
    {
        pixels = {};
        update();
        changed();
    }
    void choose(Tool next)
    {
        if (busy()) return;
        tool = next;
        message.clear();
        state.chosen.clear();
        setCursor(tool == Tool::Select ? Qt::ArrowCursor : Qt::CrossCursor);
        setFocus();
        refresh();
    }
    void history(bool back)
    {
        if (busy()) return;
        auto& src = back ? undo : redo;
        if (src.isEmpty()) return;
        (back ? redo : undo).append(state);
        state = src.takeLast();
        if (tool != Tool::Select) state.chosen.clear();
        message.clear();
        refresh();
    }
    bool cancel()
    {
        if (!busy()) return false;
        if (gesture == Gesture::Pan) pan = oldPan;
        else state = before;
        gesture = Gesture::Idle;
        message.clear();
        refresh();
        return true;
    }
    void setInk(QColor next)
    {
        if (busy() || !next.isValid()) return;
        ink = next;
        if (tool == Tool::Erase) choose(Tool::Brush);
        if (selected())
        {
            start(Gesture::Move);
            for (const int i : std::as_const(state.chosen)) state.marks[i].color = next;
            finish();
        }
        else refresh();
    }
    void startSize()
    {
        if (selected() && !busy()) start(Gesture::Size);
    }
    void adjust(int value)
    {
        if (busy() && gesture != Gesture::Size) return;
        if (selected())
        {
            const bool single = !busy();
            if (single) startSize();
            mark().size = value;
            if (single) { finish(); return; }
        }
        else (tool == Tool::Erase ? eraser : size) = value;
        refresh();
    }
    void finishSize() { if (gesture == Gesture::Size) finish(); }
    void command(int key)
    {
        if (busy() || !selected()) return;
        auto& chosen = state.chosen;
        auto& marks = state.marks;
        start(Gesture::Move);
        switch (key)
        {
        case Qt::Key_Delete:
        case Qt::Key_Backspace:
            for (auto it = chosen.crbegin(); it != chosen.crend(); ++it) marks.removeAt(*it);
            chosen.clear();
            break;
        case Qt::Key_PageUp:
            if (chosen.last()+1 < marks.size())
                for (auto it = chosen.rbegin(); it != chosen.rend(); ++it)
                {
                    marks.swapItemsAt(*it,*it+1);
                    ++*it;
                }
            break;
        case Qt::Key_PageDown:
            if (chosen.first() > 0)
                for (auto& i : chosen)
                {
                    marks.swapItemsAt(i,i-1);
                    --i;
                }
            break;
        case Qt::Key_D:
        {
            Marks copies;
            for (int i : std::as_const(chosen)) copies.append(marks.at(i));
            if (room(PointCount(copies),int(copies.size())))
            {
                chosen.clear();
                for (const auto& m : std::as_const(copies))
                {
                    chosen.append(int(marks.size()));
                    marks.append(m);
                }
                moveMark({10,10});
            }
            break;
        }
        case Qt::Key_Left: moveMark({-1,0}); break;
        case Qt::Key_Right: moveMark({1,0}); break;
        case Qt::Key_Down: moveMark({0,1}); break;
        case Qt::Key_Up: moveMark({0,-1}); break;
        default: break;
        }
        finish();
        setFocus();
    }

    void magnify(double next, std::optional<QPointF> anchor = {})
    {
        if (busy()) return;
        const auto center = QRectF(rect()).center();
        const auto keep = anchor.value_or(center) - center;
        const auto old = zoom;
        zoom = std::clamp(next,1.,8.);
        pan = keep - (keep - pan) * (zoom / old);
        constrainView();
        refresh();
    }

private:
    State before;
    Gesture gesture = Gesture::Idle;
    QPoint origin, fixed, opposite, boxEnd;
    int endpoint = -1;
    QImage pixels;
    QPointF pan, oldPan, press;
    std::optional<QPointF> cursorAt;
    bool space = false;
    int remaining = 0;
    double scale() const
    {
        return zoom * std::min((width()-36.) / Width, (height()-36.) / Height);
    }
    QRectF page() const
    {
        QRectF r(QPointF(), QSizeF(Width, Height)*scale());
        r.moveCenter(QRectF(rect()).center() + pan);
        return r;
    }
    void constrainView()
    {
        const auto range = (page().size() - QSizeF(width()-36,height()-36))/2;
        const auto x = std::max(0.,range.width()), y = std::max(0.,range.height());
        pan = {std::clamp(pan.x(),-x,x),std::clamp(pan.y(),-y,y)};
    }
    QPoint local(QPointF pos) const
    {
        const auto p = ((pos - page().topLeft()) / scale()).toPoint();
        return {std::clamp(p.x(),0,Width),std::clamp(p.y(),0,Height)};
    }
    QRectF selection() const
    {
        QRectF box;
        for (int i : state.chosen)
        {
            const auto& m = state.marks.at(i);
            const auto d = m.filled() ? 0 : m.size / 2.;
            box |= m.bounds().adjusted(-d,-d,d,d);
        }
        return box;
    }
    std::array<QPointF,4> corners()
    {
        const auto r = selection();
        return {r.topLeft(),r.topRight(),r.bottomRight(),r.bottomLeft()};
    }
    int handle(QPointF pos)
    {
        if (!single()) return -1;
        if (mark().tool == Tool::Line)
        {
            for (int i = 0; i < 2; ++i)
                if (QLineF(pos,page().topLeft()+QPointF(mark().points.at(i))*scale()).length() <= 7) return i;
            return -1;
        }
        if (mark().bounds().isEmpty()) return -1;
        const auto pts = corners();
        for (int i = 0; i < 4; ++i)
            if (QLineF(pos,page().topLeft()+pts[i]*scale()).length() <= 7) return i;
        return -1;
    }
    int hit(QPoint p, bool cycle = false) const
    {
        const int n = int(state.marks.size());
        const int first = (cycle && selected()) ? state.chosen.first()-1 : n-1;
        for (int offset = 0; offset < n; ++offset)
        {
            const int i = (first-offset+n)%n;
            const auto& m = state.marks[i];
            if (!m.contains(p)) continue;
            if (m.tool != Tool::Erase) return i;
            if (!cycle) break;
        }
        return -1;
    }
    bool room(int count, int added = 1)
    {
        remaining = MaxPoints - PointCount(state.marks);
        if (state.marks.size() + added <= MaxMarks && count <= remaining) return true;
        message = "This drawing is full. Remove a shape or undo a stroke to make room.";
        return false;
    }
    void start(Gesture action)
    {
        gesture = action;
        before = state;
        message.clear();
    }
    void finish()
    {
        if (before.marks != state.marks)
        {
            if (undo.size() == 100) undo.removeFirst();
            undo.append(before);
            redo.clear();
        }
        gesture = Gesture::Idle;
        refresh();
    }
    void moveMark(QPoint delta)
    {
        QRect box;
        for (int i : std::as_const(state.chosen)) box |= state.marks.at(i).points.boundingRect();
        const QPoint offset(std::clamp(delta.x(),-box.left(),Width-box.right()),
                            std::clamp(delta.y(),-box.top(),Height-box.bottom()));
        for (int i : std::as_const(state.chosen)) state.marks[i].points.translate(offset);
    }
    void extend(QPoint p, bool shift)
    {
        if (gesture == Gesture::Box)
        {
            boxEnd = p;
            const auto box = QRect(origin,p).normalized();
            state.chosen.clear();
            for (int i = 0; i < state.marks.size(); ++i)
            {
                const auto& m = state.marks.at(i);
                if (m.tool != Tool::Erase && box.contains(m.points.boundingRect())) state.chosen.append(i);
            }
        }
        else if (gesture == Gesture::Move)
        {
            state.marks = before.marks;
            moveMark(p-origin);
        }
        else if (gesture == Gesture::Resize)
        {
            if (endpoint >= 0)
            {
                mark().points[endpoint] = p;
                return;
            }
            const auto& src = before.marks.at(state.chosen.first());
            const auto r = src.bounds();
            auto target = p + (opposite - origin);
            const auto delta = opposite - fixed;
            const auto bound = [](int v,int a,int d,int limit)
            {
                return d > 0 ? std::clamp(v,a+1,limit) : std::clamp(v,0,a-1);
            };
            target = {bound(target.x(),fixed.x(),delta.x(),Width),bound(target.y(),fixed.y(),delta.y(),Height)};
            const auto from = QPointF(fixed);
            double sx = (target.x()-fixed.x())/double(delta.x());
            double sy = (target.y()-fixed.y())/double(delta.y());
            if (shift) sx = sy = std::max(std::min(sx,sy), 1./std::min(r.width(),r.height()));
            auto& pts = mark().points;
            for (int i=0; i<pts.size(); ++i)
            {
                const auto d = QPointF(src.points[i])-from;
                pts[i] = (from + QPointF(d.x()*sx,d.y()*sy)).toPoint();
            }
        }
        else if (gesture == Gesture::Draw)
        {
            auto& pts = state.marks.last().points;
            if (tool == Tool::Brush || tool == Tool::Erase)
            {
                if (pts.last() == p) return;
                if (pts.size() < remaining) pts.append(p);
                else message = "Point limit reached. Undo or remove a stroke to continue.";
            }
            else
            {
                if (shift)
                {
                    int x = p.x()-origin.x(), y = p.y()-origin.y();
                    if (tool == Tool::Line && std::abs(x) > 2*std::abs(y)) p.setY(origin.y());
                    else if (tool == Tool::Line && std::abs(y) > 2*std::abs(x)) p.setX(origin.x());
                    else
                    {
                        const int side = std::min({std::max(std::abs(x),std::abs(y)),
                            x < 0 ? origin.x() : Width-origin.x(), y < 0 ? origin.y() : Height-origin.y()});
                        p = origin + QPoint(x<0 ? -side : side,y<0 ? -side : side);
                    }
                }
                pts.last() = p;
            }
        }
    }

    void mousePressEvent(QMouseEvent* e) override
    {
        if (busy()) return;
        setFocus();
        press = e->position();
        if (e->button() == Qt::MiddleButton || (space && e->button() == Qt::LeftButton))
        {
            oldPan = pan;
            gesture = Gesture::Pan;
            setCursor(Qt::ClosedHandCursor);
            return;
        }
        const bool adding = e->modifiers().testFlag(Qt::ShiftModifier);
        const int corner = adding ? -1 : handle(press);
        if (!page().contains(press) && corner < 0) return;
        origin = local(press);
        const auto index = hit(origin, e->modifiers().testFlag(Qt::AltModifier));
        if (e->button() == Qt::RightButton)
        {
            if (index >= 0)
            {
                state.chosen.clear();
                setInk(state.marks.at(index).color);
            }
            return;
        }
        if (e->button() != Qt::LeftButton) return;
        message.clear();
        if (tool == Tool::Select)
        {
            if (corner >= 0)
            {
                endpoint = mark().tool == Tool::Line ? corner : -1;
                const auto box = mark().bounds();
                const std::array<QPointF,4> pts{box.topLeft(),box.topRight(),box.bottomRight(),box.bottomLeft()};
                opposite = pts[corner].toPoint();
                fixed = pts[(corner+2)%4].toPoint();
                start(Gesture::Resize);
            }
            else
            {
                auto& chosen = state.chosen;
                if (index < 0)
                {
                    start(Gesture::Box);
                    boxEnd = origin;
                    chosen.clear();
                }
                else if (adding && chosen.contains(index)) chosen.removeOne(index);
                else
                {
                    if (!chosen.contains(index))
                    {
                        if (!adding) chosen.clear();
                        chosen.append(index);
                        std::sort(chosen.begin(),chosen.end());
                    }
                    start(Gesture::Move);
                }
            }
        }
        else if (tool == Tool::Fill)
        {
            if (index >= 0)
            {
                start(Gesture::Move);
                state.marks[index].color = ink;
                finish();
                return;
            }
            message = "Click a shape or stroke to change its color.";
        }
        else
        {
            const bool free = tool == Tool::Brush || tool == Tool::Erase;
            if (tool == Tool::Erase && state.marks.isEmpty()) return;
            if (room(free ? 1 : 2))
            {
                start(Gesture::Draw);
                Mark added{tool, ink, diameter(), {}};
                added.points << origin;
                if (!free) added.points << origin;
                state.marks.append(added);
            }
        }
        refresh();
    }

    void mouseMoveEvent(QMouseEvent* e) override
    {
        cursorAt = e->position();
        if (busy()) { pixels = {}; updatePreview(); }
        if (gesture == Gesture::Pan)
        {
            pan = oldPan + e->position() - press;
            constrainView();
        }
        else if (!busy())
        {
            const int h = handle(e->position());
            setCursor(space ? Qt::OpenHandCursor : h >= 0 ? (h%2 == 0 ? Qt::SizeFDiagCursor : Qt::SizeBDiagCursor) :
                      tool != Tool::Select ? Qt::CrossCursor :
                      hit(local(e->position())) >= 0 ? Qt::SizeAllCursor : Qt::ArrowCursor);
        }
        else extend(local(e->position()),e->modifiers().testFlag(Qt::ShiftModifier));
        update();
    }
    void mouseReleaseEvent(QMouseEvent* e) override
    {
        if (gesture == Gesture::Pan)
        {
            gesture = Gesture::Idle;
            setCursor(tool == Tool::Select ? Qt::ArrowCursor : Qt::CrossCursor);
            return;
        }
        if (!busy() || gesture == Gesture::Size || e->button() != Qt::LeftButton) return;
        extend(local(e->position()),e->modifiers().testFlag(Qt::ShiftModifier));
        if (gesture == Gesture::Draw)
        {
            auto& added = state.marks.last();
            // A tap stamps a small circle or square without needing a precise drag.
            if (added.filled() && added.bounds().isEmpty())
            {
                const QPoint center(std::clamp(origin.x(),14,Width-14),std::clamp(origin.y(),14,Height-14));
                added.points = QPolygon{center-QPoint(14,14),center+QPoint(14,14)};
            }
        }
        finish();
    }
    void keyPressEvent(QKeyEvent* e) override
    {
        if (e->key() == Qt::Key_Escape)
        {
            if (cancel()) return;
            if (selected()) { choose(Tool::Select); return; }
        }
        if (e->key() == Qt::Key_Space) { space = true; return; }
        if (busy()) return;
        if (e->modifiers() == Qt::ControlModifier && e->key() == Qt::Key_D) { command(Qt::Key_D); return; }
        if (e->modifiers() == Qt::NoModifier)
        {
            switch (e->key())
            {
            case Qt::Key_V: choose(Tool::Select); return;
            case Qt::Key_B: choose(Tool::Brush); return;
            case Qt::Key_E: choose(Tool::Erase); return;
            case Qt::Key_L: choose(Tool::Line); return;
            case Qt::Key_O: choose(Tool::Oval); return;
            case Qt::Key_R: choose(Tool::Rect); return;
            case Qt::Key_G: choose(Tool::Fill); return;
            case Qt::Key_0: magnify(1); return;
            case Qt::Key_Delete: case Qt::Key_Backspace: case Qt::Key_Left: case Qt::Key_Right:
            case Qt::Key_Up: case Qt::Key_Down: case Qt::Key_PageUp: case Qt::Key_PageDown:
                command(e->key()); return;
            default: break;
            }
        }
        QWidget::keyPressEvent(e);
    }
    void keyReleaseEvent(QKeyEvent* e) override
    {
        if (e->key() == Qt::Key_Space) { space = false; unsetCursor(); }
        else QWidget::keyReleaseEvent(e);
    }
    void focusOutEvent(QFocusEvent* e) override
    {
        space = false;
        QWidget::focusOutEvent(e);
    }
    void wheelEvent(QWheelEvent* e) override
    {
        magnify(zoom*std::pow(1.2,e->angleDelta().y()/120.),e->position());
    }
    void resizeEvent(QResizeEvent*) override { pixels = {}; constrainView(); }
    void leaveEvent(QEvent*) override { cursorAt.reset(); update(); }

    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        const bool dark = palette().window().color().lightness() < 128;
        p.fillRect(rect(),dark ? QColor("#252526") : QColor("#efefed"));
        const auto r = page();
        p.fillRect(r.adjusted(-1,-1,1,1),dark ? QColor("#545455") : QColor("#cececb"));
        p.fillRect(r,Qt::white);
        if (showAlpha)
        {
            p.setClipRect(r);
            for (int y=0; y<height(); y+=12)
                for (int x=(y/12%2)*12; x<width(); x+=24)
                    p.fillRect(x,y,12,12,QColor("#e6e6e4"));
            p.setClipping(false);
        }
        // Isolate erasing from the paper and its surroundings. Bound the
        // backing surface to the visible region even at high magnification.
        const auto visible = r.toAlignedRect().intersected(rect());
        const auto ratio = devicePixelRatioF();
        if (pixels.isNull() || pixels.devicePixelRatio() != ratio)
        {
            pixels = QImage(visible.size()*ratio,QImage::Format_ARGB32_Premultiplied);
            pixels.setDevicePixelRatio(ratio);
            pixels.fill(Qt::transparent);
            QPainter q(&pixels);
            q.setRenderHint(QPainter::Antialiasing);
            q.translate(r.topLeft() - visible.topLeft());
            q.scale(scale(),scale());
            for (const auto& m : std::as_const(state.marks)) m.draw(q);
        }
        p.setClipRect(r);
        p.drawImage(visible.topLeft(),pixels);
        p.setClipping(false);
        p.setRenderHint(QPainter::Antialiasing);
        if (gesture == Gesture::Box)
        {
            p.setPen(QPen(QColor("#1f5eff"),1,Qt::DashLine));
            p.setBrush(QColor(31,94,255,22));
            p.drawRect(QRectF(r.topLeft()+QPointF(origin)*scale(),r.topLeft()+QPointF(boxEnd)*scale()).normalized());
            p.setBrush(Qt::NoBrush);
        }
        if (selected())
        {
            const auto box = selection();
            const QRectF outline(r.topLeft() + box.topLeft()*scale(),box.size()*scale());
            p.setPen(QPen(Qt::white,3));
            p.drawRect(outline);
            p.setPen(QPen(QColor("#1f5eff"),1.6));
            p.drawRect(outline);
            p.setBrush(Qt::white);
            if (single() && mark().tool == Tool::Line)
                for (auto point : std::as_const(mark().points))
                    p.drawEllipse(r.topLeft()+QPointF(point)*scale(),4.5,4.5);
            else if (single() && !mark().bounds().isEmpty())
                for (const auto& point : corners()) p.drawEllipse(r.topLeft()+point*scale(),4.5,4.5);
        }
        else if (cursorAt && r.contains(*cursorAt) && showSize() && gesture != Gesture::Pan)
        {
            const auto radius = diameter()*scale()/2;
            p.setPen(QPen(Qt::white,2));
            p.drawEllipse(*cursorAt,radius,radius);
            p.setPen(QPen(QColor("#334160"),1));
            p.drawEllipse(*cursorAt,radius,radius);
        }
    }
};

struct Choice
{
    Tool tool;
    const char* label;
    const char* key;
    const char* hint;
};

constexpr Choice Tools[] = {
    {Tool::Select,"Select","V","Drag a box or Shift-click to select several. Alt-click to reach underneath."},
    {Tool::Brush,"Brush","B","Draw freely. Right-click a color to pick it up."},
    {Tool::Erase,"Eraser","E","Rub out part of a drawing."},
    {Tool::Fill,"Fill","G","Choose a color, then click a shape or stroke."},
    {Tool::Line,"Line","L","Drag to draw a line. Hold Shift to snap."},
    {Tool::Oval,"Circle","O","Click to stamp or drag an oval. Hold Shift for a circle."},
    {Tool::Rect,"Square","R","Click to stamp or drag a rectangle. Hold Shift for a square."}
};

void DrawTool(QPainter& p, Tool tool, const QColor& ink)
{
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(ink);
    const auto stroke = [&](QPolygonF points)
    {
        p.setPen(QPen(ink,2,Qt::SolidLine,Qt::FlatCap,Qt::MiterJoin));
        p.setBrush(Qt::NoBrush);
        p.drawPolyline(points);
    };
    switch (tool)
    {
    case Tool::Select:
        p.drawPolygon(QPolygonF{{3,1},{3,13.5},{6.2,10.6},{8.4,15},{10.8,13.9},{8.6,9.5},{13,9.5}});
        break;
    case Tool::Brush:
    {
        QPainterPath b(QPointF(5.6,8.6));
        b.cubicTo(8.5,5,14.1,-.4,15.1,1);
        b.cubicTo(16.3,2.1,11.5,8.9,8.5,11.2);
        b.closeSubpath();
        b.moveTo(.4,14.9);
        b.cubicTo(3.5,13,2,9.8,5.5,10.1);
        b.cubicTo(10,11.2,6.9,16.5,.4,14.9);
        p.drawPath(b);
        break;
    }
    case Tool::Erase:
        p.drawPolygon(QPolygonF{{4,7},{10,1},{16,7},{10,13}});
        stroke({{6,6},{1.6,10.4},{5.2,14},{15,14}});
        break;
    case Tool::Fill:
        p.drawPolygon(QPolygonF{{1,9},{14,9},{7.5,15.6}});
        p.drawEllipse(QPointF(14,13),1.6,2.);
        stroke({{1.5,9.5},{7.5,3.5},{13.5,9.5}});
        stroke({{2.3,1},{8,7}});
        break;
    case Tool::Line:
        p.fillRect(1,11,4,4,ink);
        p.fillRect(11,1,4,4,ink);
        stroke({{3,13},{13,3}});
        break;
    case Tool::Rect:
        stroke({{1,2},{14,2},{14,14},{2,14},{2,2}});
        break;
    case Tool::Oval:
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(ink,2));
        p.drawEllipse(QRect(2,2,12,12));
        break;
    }
}

class ToolButton final : public QAbstractButton
{
public:
    Tool tool;
    ToolButton(const Choice& choice, QWidget* parent) : QAbstractButton(parent), tool(choice.tool)
    {
        setObjectName(QString("Paint") + choice.label);
        setText(choice.label);
        setToolTip(text() + " (" + choice.key + ")  " + choice.hint);
        setCheckable(true);
        setFixedWidth(64);
        setMinimumHeight(32);
        setMaximumHeight(57);
        setSizePolicy(QSizePolicy::Fixed,QSizePolicy::Expanding);
        setCursor(Qt::PointingHandCursor);
    }
    QSize sizeHint() const override { return {64,57}; }
private:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        const QColor ink = isChecked() ? QColor(Qt::white) : palette().windowText().color();
        if (isChecked()) p.fillRect(rect(),QColor("#1f5eff"));
        else if (underMouse() || hasFocus()) p.fillRect(rect(),QColor(31,94,255,25));
        const bool label = height() >= 46;
        if (label)
        {
            auto f = font();
            f.setPixelSize(12);
            f.setBold(isChecked());
            p.setFont(f);
            p.setPen(ink);
            p.drawText(QRect(0,height()/2+3,width(),20),Qt::AlignCenter,text());
        }
        p.translate(width()/2-10,height()/2-(label ? 20 : 10));
        p.scale(1.25,1.25);
        DrawTool(p,tool,ink);
    }
};

class Swatch final : public QAbstractButton
{
public:
    QColor color;
    Swatch(QWidget* parent, QColor value) : QAbstractButton(parent), color(value)
    {
        setFixedSize(32,32);
        setObjectName(color.isValid() ? "Paint" + color.name() : "PaintCustom");
        setToolTip(color.isValid() ? color.name().toUpper() : "Choose another color");
        setAccessibleName(toolTip());
        setCursor(Qt::PointingHandCursor);
    }
private:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        if (color.isValid()) p.fillRect(rect(),color);
        const auto ink = palette().windowText().color();
        p.setPen(underMouse() || hasFocus() ? ink : QColor(127,127,127,90));
        p.drawRect(rect().adjusted(0,0,-1,-1));
        if (!color.isValid())
        {
            p.fillRect(9,15,14,2,ink);
            p.fillRect(15,9,2,14,ink);
        }
        else if (isChecked())
        {
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(QPen(color.lightnessF() < .65 ? Qt::white : Qt::black,2));
            p.drawPolyline(QPolygonF{{9,16},{14,21},{23,11}});
        }
    }
};

class Thumbnail final : public QWidget
{
public:
    Thumbnail(Paper* paper, const PaintPreview& context) :
        QWidget(paper->parentWidget()), paper_(paper), context_(context)
    {
        setObjectName("PaintPreview");
        setAccessibleName(context.placed ? "Local scene preview" : "Drawing preview");
        setToolTip(context.placed ? "Front view of nearby parts under the same parent, captured when opened."
                                  : "The white paper is transparent in the saved drawing.");
        setFixedHeight(164);
    }
private:
    Paper* paper_;
    PaintPreview context_;
    void paintEvent(QPaintEvent*) override
    {
        // Isolate the eraser: it removes this sprite's own ink only.
        QImage layer(Width,Height,QImage::Format_ARGB32_Premultiplied);
        layer.fill(Qt::transparent);
        {
            QPainter pen(&layer);
            pen.setRenderHint(QPainter::Antialiasing);
            for (const auto& mark : std::as_const(paper_->state.marks)) mark.draw(pen);
        }
        QPainter p(this);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        const bool dark = palette().window().color().lightness() < 128;
        p.fillRect(rect(),dark ? QColor("#252526") : QColor("#efefed"));
        if (context_.placed)
        {
            p.translate(width()/2.-132,height()/2.-132);
            p.drawImage(0,0,context_.behind);
            p.save();
            p.setWorldTransform(context_.placement,true);
            p.drawImage(0,0,layer);
            p.restore();
            p.drawImage(0,0,context_.inFront);
        }
        else
        {
            for (int y=0; y<height(); y+=12)
                for (int x=(y/12%2)*12; x<width(); x+=24)
                    p.fillRect(x,y,12,12,dark ? QColor("#323233") : QColor("#fafafa"));
            const auto size = layer.size().scaled(this->size(),Qt::KeepAspectRatio);
            p.drawImage(QRect(QPoint((width()-size.width())/2,(height()-size.height())/2),size),layer);
        }
    }
};

class Options final : public QScrollArea
{
public:
    QWidget* preview = nullptr;
    using QScrollArea::QScrollArea;
    void resizeEvent(QResizeEvent* e) override
    {
        QScrollArea::resizeEvent(e);
        if (preview) preview->setVisible(height() >= 548);
    }
};
} // namespace

std::function<bool()> BuildPaint(DrawingDialog& dialog, QVBoxLayout& body, const QJsonObject& model,
                                 const QString& name, bool copy, const QString& target, const PaintPreview& preview,
                                 DrawingDialog::Save save, bool& dirty, bool forScene, const CanvasModel* canvas)
{
    auto* host = &dialog;
    const bool applying = !target.isEmpty();
    const bool dark = IsDarkTheme();
    const auto edge = dark ? "#464648" : "#d7d7d4";
    const auto base = dark ? "#19191b" : "#ffffff";
    const auto ink = dark ? "#f7f7f6" : "#171719";
    const auto muted = dark ? "#b3b3ba" : "#62646b";
    const QString paintTitle = (applying ? target + " | Appearance" : name) + " | Saga Canvas";
    dialog.setWindowTitle(paintTitle);
    dialog.setStyleSheet(QString(R"(
        QDialog#SagaDrawingDialog, QWidget#PaintControls, QScrollArea#PaintOptions { background: %1; }
        QLabel, QLineEdit, QPushButton { color: %2; font-size: 13px; background: transparent; }
        QLabel#CanvasBrand { font-size: 20px; font-weight: bold; }
        QLabel[paintTitle="true"] { font-weight: bold; font-size: 14px; }
        QLabel[paintHint="true"] { font-size: 12px; color: %4; }
        QLineEdit, QPushButton { border: 1px solid %3; padding: 0 9px; border-radius: 0; min-height: 30px; }
        QPushButton[flat="true"], QLineEdit:read-only { border-color: transparent; }
        QPushButton:hover, QLineEdit:focus, QPushButton:focus, QPushButton:checked { border-color: #1f5eff; }
        QPushButton:disabled { color: %4; }
        QPushButton#DrawingSave { color: %1; background: %2; font-weight: bold; padding: 0 16px; border: 0; }
        QPushButton#DrawingSave:disabled { background: %3; color: %4; }
        QPushButton#DrawingSave:hover:enabled { background: #1f5eff; color: white; }
        QPushButton[canvasMode="true"] { min-width: 30px; font-weight: bold; }
        QToolButton[modelTool="true"] { background: transparent; border: 0; color: %2; font-size: 12px; }
        QToolButton[modelTool="true"]:hover { background: %3; }
        QToolButton[modelTool="true"]:checked, QPushButton[canvasMode="true"]:checked {
            background: #1f5eff; color: white; font-weight: bold;
        }
        QPushButton#AssemblySave { background: %2; color: %1; border: 0; font-weight: bold; min-height: 36px; }
        QPushButton#AssemblySave:disabled { background: %3; color: %4; }
        QPushButton#AssemblySave:hover:enabled { background: #1f5eff; color: white; }
        QWidget#CanvasWorkspace3D QScrollArea { border: 0; border-left: 1px solid %3; }
        QWidget#CanvasWorkspace3D QListWidget { border: 0; font-size: 13px; }
        QWidget#CanvasWorkspace3D QListWidget::item { padding: 5px; }
        QSlider::groove:horizontal { height: 4px; background: %3; }
        QSlider::handle:horizontal { background: #1f5eff; width: 12px; margin: -6px 0; }
        QSlider::sub-page:horizontal { background: #1f5eff; }
    )").arg(base,ink,edge,muted));
    body.setContentsMargins(0,0,0,0);
    body.setSpacing(0);
    const auto rule = [=](bool vertical = false)
    {
        auto* r = new QFrame(host);
        if (vertical) r->setFixedWidth(1);
        else r->setFixedHeight(1);
        r->setStyleSheet(QString("background: %1; border: none;").arg(edge));
        return r;
    };
    const auto label = [host](QString title, const char* role = nullptr)
    {
        auto* l = new QLabel(title,host);
        l->setTextFormat(Qt::PlainText);
        if (role) l->setProperty(role,true);
        return l;
    };
    const auto button = [host](QHBoxLayout* row, QString title, QString id)
    {
        auto* b = new QPushButton(title,host);
        b->setAutoDefault(false);
        b->setObjectName(id);
        b->setCursor(Qt::PointingHandCursor);
        b->setFlat(true);
        row->addWidget(b);
        return b;
    };
    auto* bar = new QHBoxLayout;
    bar->setContentsMargins(16,9,18,9);
    bar->setSpacing(8);
    Begin(dialog,*bar,"")->hide();
    body.addLayout(bar);
    body.addWidget(rule());
    const bool unified = canvas && !applying;
    QPushButton *two = nullptr, *three = nullptr;
    if (unified)
    {
        auto* modes = new QButtonGroup(host);
        two = button(bar,"2D","Canvas2D");
        three = button(bar,"3D","Canvas3D");
        for (auto* b : {two,three})
        {
            b->setProperty("canvasMode",true);
            b->setCheckable(true);
            modes->addButton(b);
        }
        two->setToolTip("Paint a drawing");
        three->setToolTip("Build a model with shapes and project parts");
    }
    auto* paintHeader = new QWidget(host);
    auto* header = new QHBoxLayout(paintHeader);
    header->setContentsMargins(0,0,0,0);
    header->setSpacing(8);
    bar->addWidget(paintHeader,1);
    const auto initial = Read(model);
    if (!initial)
    {
        body.addWidget(label("This drawing has unsupported marks. The original is unchanged."));
        auto* back = button(header,"Back","DrawingBack");
        QObject::connect(back,&QPushButton::clicked,host,&QDialog::reject);
        return {};
    }
    auto* field = new QLineEdit(forScene ? QString{} : name,host);
    if (forScene)
    {
        field->setPlaceholderText("Name (optional)");
        field->setToolTip("Leave blank to use " + name);
    }
    const auto drawingName = [field,forScene,name]
    {
        return forScene && field->text().trimmed().isEmpty() ? name : field->text();
    };
    field->setObjectName("DrawingName");
    field->setAccessibleName("Drawing name");
    field->setMaxLength(48);
    field->setReadOnly(!model.isEmpty() && !copy);
    field->setMinimumWidth(56);
    field->setMaximumWidth(244);
    field->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
    header->addWidget(rule(true));
    if (applying)
    {
        const auto crumb = [&](const QString& text)
        {
            auto* item = label(dialog.fontMetrics().elidedText(text,Qt::ElideRight,164));
            item->setToolTip(text);
            item->setSizePolicy(QSizePolicy::Preferred,QSizePolicy::Preferred);
            item->setMinimumWidth(28);
            header->addWidget(item);
            header->addWidget(label(QStringLiteral("  ›  "),"paintHint"));
        };
        if (!preview.scene.isEmpty()) crumb(preview.scene);
        crumb(target);
        header->addWidget(label("Appearance","paintTitle"));
    }
    else
    {
        if (!unified) header->addWidget(label(forScene ? "Draw" : "Kit   ›   Drawing   ›","paintTitle"));
        header->addWidget(field,2);
    }
    header->addStretch(1);
    const auto historyButton = [&](QString title, EditorIcon icon, QString shortcut)
    {
        auto* b = button(header,title,"Drawing"+title);
        b->setAccessibleName(title);
        b->setToolTip(title+" ("+shortcut+")");
        const auto image = MakeEditorIcon(icon);
        if (!image.isNull())
        {
            b->setText({});
            b->setIcon(image);
            b->setFixedWidth(36);
        }
        return b;
    };
    auto* undo = historyButton("Undo",EditorIcon::Undo,"Ctrl+Z");
    auto* redo = historyButton("Redo",EditorIcon::Redo,"Ctrl+Y");
    header->addWidget(rule(true));
    auto* cancel = button(header,"Cancel","DrawingCancel");
    auto* saveOnly = forScene ? button(header,"Save only","DrawingSaveOnly") : nullptr;
    if (saveOnly) saveOnly->setToolTip("Save in this project without adding to the scene (Ctrl+S)");
    QString shortName = dialog.fontMetrics().elidedText(target,Qt::ElideRight,157);
    auto* commit = button(header,applying ? "Apply to " + shortName.replace("&","&&") :
                          forScene ? "Add to scene" : copy ? "Save copy" : "Save drawing","DrawingSave");
    commit->setFixedHeight(36);
    if (forScene) commit->setToolTip("Save this drawing and add it to the current scene");
    if (applying) commit->setToolTip("Save a new drawing and apply it only to " + target);

    auto* surface = new Paper(host,*initial);
    auto* area = new QHBoxLayout;
    area->setSpacing(0);
    auto* paintPage = new QWidget(host);
    paintPage->setObjectName("CanvasWorkspace2D");
    auto* page = new QVBoxLayout(paintPage);
    page->setContentsMargins(0,0,0,0);
    page->setSpacing(0);
    body.addWidget(paintPage,1);
    page->addLayout(area,1);
    auto* tools = new QVBoxLayout;
    tools->setContentsMargins(8,12,8,8);
    tools->setSpacing(5);
    area->addLayout(tools);
    auto* group = new QButtonGroup(host);
    for (const auto& choice : Tools)
    {
        if (choice.tool == Tool::Brush || choice.tool == Tool::Line)
        {
            tools->addSpacing(2);
            tools->addWidget(rule());
            tools->addSpacing(2);
        }
        auto* b = new ToolButton(choice,host);
        group->addButton(b,int(choice.tool));
        tools->addWidget(b);
    }
    tools->addStretch();
    QObject::connect(group,&QButtonGroup::idClicked,host,[surface](int id) { surface->choose(Tool(id)); });
    area->addWidget(rule(true));
    area->addWidget(surface,1);
    area->addWidget(rule(true));

    auto* panel = new Options(host);
    panel->setObjectName("PaintOptions");
    panel->setFrameShape(QFrame::NoFrame);
    panel->setWidgetResizable(true);
    panel->setFixedWidth(304);
    panel->setSizePolicy(QSizePolicy::Fixed,QSizePolicy::Ignored);
    auto* controls = new QWidget;
    controls->setObjectName("PaintControls");
    auto* column = new QVBoxLayout(controls);
    column->setContentsMargins(0,0,0,0);
    column->setSpacing(0);
    panel->setWidget(controls);
    area->addWidget(panel);
    auto* card = panel->preview = new QWidget(controls);
    auto* info = new QVBoxLayout(card);
    info->setSpacing(13);
    info->setContentsMargins(19,18,19,17);
    info->addWidget(label(preview.placed ? "Scene preview" : "Drawing preview","paintTitle"));
    auto* thumb = new Thumbnail(surface,preview);
    info->addWidget(thumb);
    surface->updatePreview = [thumb] { thumb->update(); };
    auto* note = label(applying ? "Only this part will change." : "White paper stays transparent.","paintHint");
    info->addWidget(note);
    column->addWidget(card);
    column->addWidget(rule());
    auto* heading = new QHBoxLayout;
    heading->setContentsMargins(19,14,19,14);
    heading->setSpacing(10);
    auto* symbol = label({});
    symbol->setFixedSize(20,20);
    auto* title = label({},"paintTitle");
    heading->addWidget(symbol);
    heading->addWidget(title,1);
    column->addLayout(heading);
    auto* underline = new QHBoxLayout;
    underline->setContentsMargins(0,0,0,0);
    underline->setSpacing(0);
    auto* accent = rule();
    accent->setFixedSize(84,2);
    accent->setStyleSheet("background: #1f5eff; border: none;");
    auto* lead = rule();
    lead->setFixedWidth(19);
    underline->addWidget(lead);
    underline->addWidget(accent);
    underline->addWidget(rule(),1);
    column->addLayout(underline);
    auto* details = new QVBoxLayout;
    details->setContentsMargins(19,16,19,14);
    details->setSpacing(16);
    column->addLayout(details);
    auto* colorBox = new QWidget(controls);
    auto* colors = new QVBoxLayout(colorBox);
    colors->setSpacing(16);
    colors->setContentsMargins(0,0,0,0);
    auto* colorRow = new QHBoxLayout;
    colorRow->addWidget(label("Color","paintTitle"));
    colorRow->addStretch();
    auto* custom = button(colorRow,{},"PaintColor");
    custom->setFlat(false);
    custom->setFixedWidth(116);
    custom->setAccessibleName("Choose color");
    colors->addLayout(colorRow);
    auto* options = new QGridLayout;
    options->setSpacing(6);
    colors->addLayout(options);
    details->addWidget(colorBox);
    QList<Swatch*> palette;
    for (auto hex : {"#27304b","#a3aec6","#ffffff","#a96847","#f04c61","#ff8b38","#ffca45",
                     "#69cd61","#18bc99","#31bfec","#336af7","#865be8","#f275ac",""})
    {
        auto* chip = new Swatch(host, QColor(QString::fromLatin1(hex)));
        chip->setCheckable(true);
        int index = int(palette.size());
        palette.append(chip);
        options->addWidget(chip,index/7,index%7);
        QObject::connect(chip,&QAbstractButton::clicked,host,[=]
        {
            const auto ink = chip->color.isValid() ? chip->color :
                QColorDialog::getColor(surface->color(),host,"Choose color");
            if (ink.isValid()) surface->setInk(ink);
            else surface->refresh();
            surface->setFocus();
        });
    }
    QObject::connect(custom,&QPushButton::clicked,palette.last(),&QAbstractButton::click);
    auto* sizing = new QWidget(controls);
    auto* sizeGroup = new QVBoxLayout(sizing);
    sizeGroup->setContentsMargins(0,5,0,0);
    sizeGroup->setSpacing(8);
    auto* sizeRow = new QHBoxLayout;
    sizeRow->addWidget(label("Size","paintTitle"));
    sizeRow->addStretch();
    auto* sizeText = label({});
    sizeText->setFixedSize(66,32);
    sizeText->setAlignment(Qt::AlignCenter);
    sizeText->setStyleSheet(QString("border: 1px solid %1;").arg(edge));
    sizeRow->addWidget(sizeText);
    sizeGroup->addLayout(sizeRow);
    auto* thickness = new QSlider(Qt::Horizontal,host);
    thickness->setObjectName("PaintSize");
    thickness->setAccessibleName("Stroke size");
    thickness->setRange(1,64);
    thickness->setFixedHeight(24);
    sizeGroup->addWidget(thickness);
    details->addWidget(sizing);
    QObject::connect(thickness,&QSlider::sliderPressed,surface,&Paper::startSize);
    QObject::connect(thickness,&QSlider::valueChanged,surface,&Paper::adjust);
    QObject::connect(thickness,&QSlider::sliderReleased,surface,&Paper::finishSize);
    auto* acts = new QWidget(controls);
    auto* commands = new QVBoxLayout(acts);
    commands->setContentsMargins(0,6,0,0);
    commands->setSpacing(8);
    auto* edit = new QHBoxLayout;
    auto* order = new QHBoxLayout;
    commands->addLayout(edit);
    commands->addLayout(order);
    details->addWidget(acts);
    auto* duplicate = button(edit,"Duplicate","PaintDuplicate");
    auto* lower = button(order,"Move back","PaintLower");
    auto* raise = button(order,"Move forward","PaintRaise");
    auto* remove = button(edit,"Delete","PaintDelete");
    for (auto* action : {duplicate,lower,raise,remove})
    {
        action->setFlat(false);
        action->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
    }
    if (applying)
    {
        auto* source = new QHBoxLayout;
        source->addWidget(label("Save as","paintHint"));
        source->addWidget(field,1);
        details->addLayout(source);
    }
    column->addStretch();
    duplicate->setToolTip("Duplicate (Ctrl+D)");
    lower->setToolTip("Move back one step (Page Down)");
    raise->setToolTip("Move forward one step (Page Up)");
    const auto action = [surface](QPushButton* b, int key)
    {
        QObject::connect(b,&QPushButton::clicked,surface,[=] { surface->command(key); });
    };
    action(duplicate,Qt::Key_D);
    action(remove,Qt::Key_Delete);
    action(lower,Qt::Key_PageDown);
    action(raise,Qt::Key_PageUp);
    page->addWidget(rule());
    auto* footer = new QHBoxLayout;
    footer->setSpacing(2);
    footer->setContentsMargins(20,1,16,1);
    page->addLayout(footer);
    auto* alpha = button(footer,"","PaintTransparency");
    alpha->setCheckable(true);
    alpha->setAccessibleName("Show transparency");
    alpha->setToolTip("Show transparent areas. The paper stays out of the game.");
    alpha->setFixedWidth(34);
    QPixmap pattern(16,16);
    pattern.fill(Qt::white);
    {
        QPainter p(&pattern);
        for (int y=0; y<4; ++y)
            for (int x=y%2; x<4; x+=2) p.fillRect(x*4,y*4,4,4,QColor("#717174"));
    }
    alpha->setIcon(QIcon(pattern));
    QObject::connect(alpha,&QPushButton::toggled,surface,[surface](bool checked)
    {
        surface->showAlpha = checked;
        surface->setFocus();
        surface->update();
    });
    footer->addSpacing(23);
    footer->addWidget(rule(true));
    footer->addSpacing(12);
    auto* status = label({},"paintHint");
    status->setObjectName("DrawingStatus");
    status->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
    footer->addWidget(status,1);
    auto* less = button(footer,"-","PaintOut");
    auto* fit = button(footer,"Fit","PaintFit");
    auto* more = button(footer,"+","PaintIn");
    fit->setToolTip("Fit drawing (0). Space + drag to pan.");
    less->setFixedWidth(34);
    more->setFixedWidth(34);
    fit->setFixedWidth(74);
    QObject::connect(less,&QPushButton::clicked,host,[surface] { surface->magnify(surface->zoom/1.25); });
    QObject::connect(more,&QPushButton::clicked,host,[surface] { surface->magnify(surface->zoom*1.25); });
    QObject::connect(fit,&QPushButton::clicked,host,[surface] { surface->magnify(1); });

    // The two drafts stay alive while switching. Saving closes the window,
    // so confirm explicitly if the other draft also has unsaved work.
    const auto confirmOther = [host](const QString& other)
    {
        return QMessageBox::question(host, "Save only this draft?",
            "The " + other + " draft has unsaved changes. Save this draft and discard the other one?",
            QMessageBox::Save | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Save;
    };
    const auto paintChanged = [surface,initial,drawingName,name]
    {
        return surface->state.marks != *initial || drawingName() != name;
    };
    AssemblyWorkspace* modelPage = nullptr;
    QWidget* modelHeader = nullptr;
    if (unified)
    {
        modelHeader = new QWidget(host);
        bar->addWidget(modelHeader,1);
        auto* actions = new QHBoxLayout(modelHeader);
        actions->setContentsMargins(0,0,0,0);
        actions->setSpacing(8);
        actions->addWidget(rule(true));
        const auto guard = [paintChanged,confirmOther](CanvasModel::Apply action) -> CanvasModel::Apply
        {
            if (!action) return {};
            return [=](const DrawingAssembly& draft) -> std::string
            {
                if (paintChanged() && !confirmOther("2D")) return "Both drafts are still open.";
                return action(draft);
            };
        };
        modelPage = new AssemblyWorkspace(dialog,canvas->draft,canvas->models,canvas->read,
                                          guard(canvas->place),actions,canvas->store);
        body.addWidget(modelPage,1);
    }

    surface->changed = [=,&dirty]
    {
        static const QRegularExpression pattern("^[a-zA-Z0-9][a-zA-Z0-9_-]{0,47}$");
        const auto currentName = drawingName();
        const bool named = pattern.match(currentName).hasMatch();
        const bool selected = surface->selected();
        const bool idle = !surface->busy();
        const bool modified = surface->state.marks != *initial;
        dirty = modified || currentName != name || (modelPage && modelPage->Dirty());
        undo->setEnabled(idle && !surface->undo.empty());
        redo->setEnabled(idle && !surface->redo.empty());
        commit->setEnabled(named && idle && !surface->state.marks.isEmpty() && (!applying || modified));
        if (saveOnly) saveOnly->setEnabled(commit->isEnabled());
        group->button(int(surface->tool))->setChecked(true);
        for (const auto& choice : Tools)
            if (choice.tool == surface->tool) status->setText(choice.hint);
        if (selected) status->setText(surface->single() ? "Shift-click to add." :
                                      QString("%1 selected").arg(surface->state.chosen.size()));
        if (!named) status->setText("Use letters A-Z, digits, dashes or underscores. Start with a letter or digit.");
        if (!surface->message.isEmpty()) status->setText(surface->message);
        status->setToolTip(status->text());
        for (auto* chip : palette)
        {
            chip->setChecked(chip->color == surface->color() && surface->tool != Tool::Erase);
        }
        const auto tool = surface->single() ? surface->mark().tool : surface->tool;
        for (const auto& choice : Tools)
            if (choice.tool == tool) title->setText(choice.label);
        if (selected && !surface->single()) title->setText(QString("%1 selected").arg(surface->state.chosen.size()));
        QPixmap glyph(40,40);
        glyph.fill(Qt::transparent);
        {
            QPainter painter(&glyph);
            painter.scale(2.5,2.5);
            DrawTool(painter,tool,QColor(ink));
        }
        glyph.setDevicePixelRatio(2.);
        symbol->setPixmap(glyph);
        QPixmap patch(18,18);
        patch.fill(surface->color());
        custom->setIcon(QIcon(patch));
        custom->setText(surface->color().name().toUpper());
        colorBox->setVisible(tool != Tool::Erase && (surface->tool != Tool::Select || selected));
        sizing->setVisible(surface->showSize());
        acts->setVisible(selected);
        surface->updatePreview();
        const QSignalBlocker block(thickness);
        thickness->setValue(surface->diameter());
        sizeText->setText(QString("%1 px").arg(surface->diameter()));
        for (auto* b : {duplicate,lower,raise,remove})
        {
            b->setEnabled(idle);
        }
        lower->setEnabled(idle && selected && surface->state.chosen.first() > 0);
        raise->setEnabled(idle && selected && surface->state.chosen.last()+1 < surface->state.marks.size());
        less->setEnabled(surface->zoom > 1);
        more->setEnabled(surface->zoom < 8);
        fit->setText(surface->zoom == 1 ? "Fit" : QString("%1%").arg(qRound(surface->zoom*100)));
    };
    QObject::connect(undo,&QPushButton::clicked,host,[surface] { surface->history(true); });
    QObject::connect(redo,&QPushButton::clicked,host,[surface] { surface->history(false); });
    QObject::connect(field,&QLineEdit::textChanged,host,[surface]
    {
        surface->message.clear();
        surface->refresh();
    });
    QObject::connect(cancel,&QPushButton::clicked,host,&QDialog::reject);
    const auto finish = [=](int result)
    {
        if (!commit->isEnabled() || (modelPage && modelPage->Dirty() && !confirmOther("3D"))) return;
        const auto id = "drawing." + drawingName().toStdString();
        const auto error = save(id,Write(surface->state.marks,model,id));
        if (!error.empty())
        {
            surface->message = QString::fromStdString(error);
            surface->refresh();
            return;
        }
        host->done(result);
    };
    QObject::connect(commit,&QPushButton::clicked,host,[finish,forScene]
    {
        finish(forScene ? DrawingDialog::AddToScene : int(QDialog::Accepted));
    });
    if (saveOnly)
        QObject::connect(saveOnly,&QPushButton::clicked,host,[finish] { finish(QDialog::Accepted); });
    auto* undoKey = new QShortcut(QKeySequence::Undo,host,[undo] { undo->click(); });
    auto* redoKey = new QShortcut(QKeySequence::Redo,host,[redo] { redo->click(); });
    auto* saveKey = new QShortcut(QKeySequence::Save,host,[saveButton = saveOnly ? saveOnly : commit] { saveButton->click(); });
    surface->choose(Tool::Brush);
    if (modelPage)
    {
        const auto switchTo = [=](bool modelMode)
        {
            if (modelMode) surface->cancel();
            else modelPage->CancelGesture();
            two->setChecked(!modelMode);
            three->setChecked(modelMode);
            for (auto* key : {undoKey,redoKey,saveKey}) key->setEnabled(!modelMode);
            paintHeader->setVisible(!modelMode);
            paintPage->setVisible(!modelMode);
            modelHeader->setVisible(modelMode);
            modelPage->setVisible(modelMode);
            host->setWindowTitle(modelMode ? "3D | Saga Canvas" : paintTitle);
            if (modelMode) modelPage->setFocus(Qt::OtherFocusReason);
            else surface->setFocus(Qt::OtherFocusReason);
        };
        QObject::connect(two,&QPushButton::clicked,host,[switchTo] { switchTo(false); });
        QObject::connect(three,&QPushButton::clicked,host,[switchTo] { switchTo(true); });
        modelPage->resumePainting = [paintChanged,switchTo,surface]
        {
            if (!paintChanged()) return false;
            switchTo(false);
            surface->message = "Model saved to My Kit. Your drawing is still open.";
            surface->refresh();
            return true;
        };
        switchTo(canvas->startIn3D);
        return [=,&dirty]
        {
            if (modelPage->isVisible() ? modelPage->CancelGesture() : surface->cancel()) return true;
            dirty = paintChanged() || modelPage->Dirty();
            return false;
        };
    }
    return [surface] { return surface->cancel(); };
}
} // namespace SagaEditor::Canvas
