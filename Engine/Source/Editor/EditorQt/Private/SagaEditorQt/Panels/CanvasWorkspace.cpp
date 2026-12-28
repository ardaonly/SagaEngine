// SPDX-License-Identifier: MPL-2.0
#include "CanvasWorkspace.h"
#include "SagaEditorQt/EditorIcons.h"

#include <QApplication>
#include <QDialog>
#include <QHBoxLayout>
#include <QIconEngine>
#include <QKeyEvent>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QScreen>
#include <QScrollArea>
#include <QShortcut>
#include <QToolButton>

namespace SagaEditor::Canvas
{
namespace
{
// Draw on demand, so the glyphs follow the editor palette and display scale.
class CanvasIcon final : public QIconEngine
{
public:
    explicit CanvasIcon(Symbol symbol) : symbol_(symbol) {}
    QIconEngine* clone() const override { return new CanvasIcon(symbol_); }
    QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override
    {
        QPixmap image(size);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        paint(&painter, image.rect(), mode, state);
        return image;
    }
    void paint(QPainter* painter, const QRect& rect, QIcon::Mode mode, QIcon::State state) override
    {
        const auto palette = QApplication::palette();
        QColor ink = palette.color(mode == QIcon::Disabled ? QPalette::Disabled : QPalette::Active,
                                   QPalette::Text);
        if (state == QIcon::On && mode != QIcon::Disabled)
            ink = symbol_ >= Symbol::Select && symbol_ <= Symbol::Scale ? QColor(Qt::white) : palette.link().color();
        auto& p = *painter;
        p.save();
        p.translate(rect.topLeft());
        p.scale(rect.width()/24., rect.height()/24.);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(ink, 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        const auto lines = [&](QPolygonF path) { p.drawPolyline(path); };
        const auto plate = [&](int y)
        {
            p.drawPolygon(QPolygonF{{3.,double(y)},{12.,y-4.},{21.,double(y)},{12.,y+4.}});
        };
        switch (symbol_)
        {
        case Symbol::Canvas:
        {
            const auto logo = MakeSagaLogo(IsDarkTheme(),24);
            if (!logo.isNull()) p.drawPixmap(QRect(0,0,24,24),logo);
            break;
        }
        case Symbol::Select:
            p.setBrush(p.pen().color());
            p.drawPolygon(QPolygonF{{5,3},{19,13},{13,14},{17,20},{14,22},{10,15},{5,19}});
            break;
        case Symbol::Move:
            lines({{12,2},{12,22}}); lines({{2,12},{22,12}});
            lines({{9,5},{12,2},{15,5}}); lines({{9,19},{12,22},{15,19}});
            lines({{5,9},{2,12},{5,15}}); lines({{19,9},{22,12},{19,15}});
            break;
        case Symbol::Rotate:
            p.drawArc(QRectF(4,4,16,16), 30*16, 300*16);
            lines({{15,8},{20,8},{20,3}});
            break;
        case Symbol::Scale:
            p.drawRect(QRectF(4,11,9,9));
            lines({{10,14},{20,4}}); lines({{14,4},{20,4},{20,10}});
            break;
        case Symbol::Cube:
            plate(7);
            lines({{3,7},{3,17},{12,21},{21,17},{21,7}});
            lines({{12,11},{12,21}});
            break;
        case Symbol::Sphere:
            p.drawEllipse(QRectF(3,3,18,18));
            p.drawEllipse(QRectF(8,3,8,18));
            p.drawArc(QRectF(3,9,18,6),180*16,180*16);
            break;
        case Symbol::Cylinder:
            p.drawEllipse(QRectF(4,3,16,6));
            lines({{4,6},{4,18}});
            lines({{20,6},{20,18}});
            p.drawArc(QRectF(4,15,16,6),180*16,180*16);
            break;
        case Symbol::FullScreen:
            lines({{3,9},{3,4},{8,4}}); lines({{16,4},{21,4},{21,9}});
            lines({{3,15},{3,20},{8,20}}); lines({{16,20},{21,20},{21,15}});
            break;
        case Symbol::Focus:
            p.drawRect(QRectF(2,4,20,16)); p.drawLine(15,4,15,20);
            p.fillRect(QRectF(16,5,5,14),ink); break;
        case Symbol::Pen:
            lines({{3,21},{6,7},{14,5},{19,10},{17,18},{3,21},{10,14}});
            p.drawEllipse(QPointF(11,13),2,2); p.drawLine(16,2,22,8); break;
        case Symbol::Pencil:
            lines({{3,21},{4,16},{17,3},{21,7},{8,20},{3,21}});
            p.drawLine(14,6,18,10); break;
        case Symbol::Curve:
        {
            QPainterPath path(QPointF(4,19));
            path.cubicTo(5,2,19,22,20,5);
            p.drawPath(path);
            p.drawEllipse(QPointF(4,19),2,2); p.drawEllipse(QPointF(20,5),2,2); break;
        }
        case Symbol::Rectangle: p.drawRect(QRectF(3,5,18,14)); break;
        case Symbol::Ellipse: p.drawEllipse(QRectF(3,4,18,16)); break;
        case Symbol::Mirror:
            p.drawLine(12,2,12,22);
            lines({{8,5},{2,18},{8,18},{8,5}}); lines({{16,5},{22,18},{16,18},{16,5}}); break;
        case Symbol::Pull:
            plate(17); p.drawLine(12,14,12,2); lines({{8,6},{12,2},{16,6}}); break;
        case Symbol::Inset:
            p.drawRect(QRectF(3,3,18,18)); p.drawRect(QRectF(8,8,8,8)); break;
        case Symbol::Taper:
            lines({{3,20},{8,4},{16,4},{21,20},{3,20}}); break;
        case Symbol::Panel:
            plate(7); lines({{3,7},{3,16},{12,21},{21,16},{21,7}});
            p.drawLine(12,11,12,21); break;
        case Symbol::Star:
            lines({{12,2},{15,9},{22,9},{16,14},{18,21},{12,17},{6,21},{8,14},{2,9},{9,9},{12,2}}); break;
        case Symbol::Bolt: lines({{13,2},{4,14},{11,14},{9,22},{20,9},{13,9},{16,2},{13,2}}); break;
        case Symbol::Shield: lines({{3,6},{12,2},{21,6},{19,16},{12,22},{5,16},{3,6}}); break;
        case Symbol::Bot:
            p.drawRect(QRectF(3,7,18,13)); p.drawLine(12,3,12,7);
            p.drawLine(8,12,8,15); p.drawLine(16,12,16,15); break;
        case Symbol::Tower:
            lines({{6,21},{6,10},{3,8},{3,3},{8,3},{8,6},{16,6},{16,3},{21,3},{21,8},{18,10},{18,21},{6,21}});
            p.drawLine(12,13,12,16); break;
        case Symbol::Rocket:
            lines({{8,18},{8,8},{12,2},{16,8},{16,18},{8,18}});
            lines({{8,12},{4,16},{4,20},{8,18}}); lines({{16,12},{20,16},{20,20},{16,18}});
            p.drawLine(12,20,12,22); break;
        }
        p.restore();
    }
private:
    Symbol symbol_;
};
} // namespace

QIcon Icon(Symbol symbol) { return QIcon(new CanvasIcon(symbol)); }

QLabel* Begin(QDialog& dialog, QHBoxLayout& top, const QString& mode)
{
    dialog.setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    dialog.setWindowFlag(Qt::WindowMaximizeButtonHint);
    dialog.setWindowIcon(Icon(Symbol::Canvas));
    // Use the owner's monitor, in logical pixels. Keep a useful restore size.
    auto* screen = dialog.parentWidget() ? dialog.parentWidget()->screen() : dialog.screen();
    if (screen)
    {
        dialog.setScreen(screen);
        const auto work = screen->availableGeometry();
        QRect normal(QPoint(), work.size() * 0.88);
        normal.moveCenter(work.center());
        dialog.setGeometry(normal);
    }
    dialog.setWindowState(Qt::WindowMaximized);

    auto* mark = new QLabel(&dialog);
    mark->setPixmap(Icon(Symbol::Canvas).pixmap(QSize(28,28), dialog.devicePixelRatioF()));
    top.addWidget(mark);
    auto* title = new QLabel("Saga Canvas", &dialog);
    title->setObjectName("CanvasBrand");
    title->setProperty("role","sectionTitle");
    top.addWidget(title);
    auto* context = new QLabel(mode, &dialog);
    context->setObjectName("CanvasMode");
    context->setProperty("role","kicker");
    top.addWidget(context);
    top.addSpacing(8);
    return context;
}

QScrollArea* Inspector(QWidget* content, int width)
{
    auto* area = new QScrollArea(content->parentWidget());
    area->setObjectName("CanvasInspector");
    area->setFrameShape(QFrame::NoFrame);
    area->setWidgetResizable(true);
    area->setFixedWidth(width);
    area->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Ignored);
    content->setBackgroundRole(QPalette::Base);
    area->setWidget(content);
    return area;
}

QWidget* Starters(QWidget* parent, std::initializer_list<std::pair<Symbol,QString>> choices,
                  const std::function<void(Symbol)>& select)
{
    auto* box = new QWidget(parent);
    auto* group = new QVBoxLayout(box);
    group->setContentsMargins(0,0,0,6);
    auto* label = new QLabel("Start with a shape", box);
    label->setProperty("role","sectionTitle");
    group->addWidget(label);
    auto* row = new QHBoxLayout;
    group->addLayout(row);
    for (const auto& [symbol,name] : choices)
    {
        auto* button = new QToolButton(box);
        button->setObjectName("CanvasStart" + name);
        button->setIcon(Icon(symbol));
        button->setIconSize(QSize(26,26));
        button->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
        button->setText(name);
        button->setToolTip("Start with an editable " + name.toLower() + ". Undo to start again.");
        button->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Fixed);
        row->addWidget(button);
        QObject::connect(button,&QToolButton::clicked,box,[select,choice = symbol] { select(choice); });
    }
    return box;
}

// Escape reaches the dialog only after the viewport had a chance to cancel a
// gesture. Back out of the view first, without changing Cancel or window close.
class ViewEscape final : public QObject
{
public:
    ViewEscape(QDialog& dialog, QToolButton* focus, QToolButton* full)
        : QObject(&dialog), focus_(focus), full_(full) { dialog.installEventFilter(this); }
private:
    QToolButton* focus_;
    QToolButton* full_;
    bool eventFilter(QObject*, QEvent* e) override
    {
        if (e->type() != QEvent::KeyPress || static_cast<QKeyEvent*>(e)->key() != Qt::Key_Escape)
            return false;
        if (full_->isChecked()) full_->click();
        else if (focus_->isChecked()) focus_->click();
        else return false;
        return true;
    }
};

void AddViewActions(QDialog& dialog, QHBoxLayout& top)
{
    const auto action = [&](const char* name, Symbol symbol, const char* tip, Qt::Key key)
    {
        auto* button = new QToolButton(&dialog);
        button->setObjectName(name);
        button->setCheckable(true);
        button->setIcon(Icon(symbol));
        button->setIconSize(QSize(20,20));
        button->setToolTip(tip);
        button->setAccessibleName(tip);
        new QShortcut(QKeySequence(key), &dialog, [button]
        {
            if (QApplication::mouseButtons() == Qt::NoButton) button->click();
        });
        top.addWidget(button);
        return button;
    };
    auto* focus = action("CanvasFocus",Symbol::Focus,"Hide or show the inspector (F10)",Qt::Key_F10);
    auto* full = action("CanvasFullScreen",Symbol::FullScreen,"Toggle full screen (F11)",Qt::Key_F11);
    new ViewEscape(dialog,focus,full);
    QObject::connect(focus, &QToolButton::toggled, &dialog, [&dialog](bool hidden)
    {
        for (auto* inspector : dialog.findChildren<QScrollArea*>("CanvasInspector"))
            inspector->setVisible(!hidden);
    });
    QObject::connect(full, &QToolButton::clicked, &dialog, [&dialog, normal = Qt::WindowStates{}]() mutable
    {
        if (dialog.isFullScreen()) dialog.setWindowState(normal);
        else
        {
            normal = dialog.windowState() & Qt::WindowMaximized;
            dialog.setWindowState(Qt::WindowFullScreen);
        }
    });
}
} // namespace SagaEditor::Canvas
