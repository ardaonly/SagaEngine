// SPDX-License-Identifier: MPL-2.0
/// @file BehaviorBlocksCanvasWidgets.h
/// @brief The small widgets the block canvas is built from, and the names it
///        shows for events, types and values. Private to the
///        BehaviorBlocksCanvas*.cpp files.

#pragma once

#include "SagaEditorQt/Panels/BehaviorBlocksCanvas.h"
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
#include "SagaEditorQt/Panels/BehaviorBlocksCanvasLook.h"

namespace SagaEditor::BehaviorBlocksCanvasDetail
{

/// The six dots of a drag handle.
class HandleDots final : public QWidget
{
public:
    HandleDots(QWidget* parent, QColor color) : QWidget(parent), color_(std::move(color))
    {
        setFixedSize(Z(8), Z(14));
        setAttribute(Qt::WA_TransparentForMouseEvents);
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(color_);
        for (const qreal y : {2.5, 7.0, 11.5})
            for (const qreal x : {2.0, 6.0}) painter.drawEllipse(QPointF(x, y), 1.0, 1.0);
    }

private:
    QColor color_;
};

/// A category square, dot or glyph.
class Swatch final : public QWidget
{
public:
    Swatch(QWidget* parent, QColor color, int size, QString glyph = {}, bool round = false)
        : QWidget(parent), color_(std::move(color)), glyph_(std::move(glyph)), round_(round)
    {
        setFixedSize(Z(size), Z(size));
        setAttribute(Qt::WA_TransparentForMouseEvents);
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        if (glyph_.isEmpty())
        {
            painter.setPen(Qt::NoPen);
            painter.setBrush(color_);
            if (round_) painter.drawEllipse(rect());
            else painter.fillRect(rect(), color_);
            return;
        }
        painter.scale(width() / 24.0, height() / 24.0);
        painter.setPen(QPen(color_, 2.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(Qt::NoBrush);
        painter.drawPath(ParseSvgPathData(glyph_));
    }

private:
    QColor color_;
    QString glyph_;
    bool round_ = false;
};

inline QString FooterTitle(const QString& fileName)
{
    return fileName.isEmpty() ? QStringLiteral("The C# your blocks write")
                              : QStringLiteral("The C# your blocks write \u00B7 %1").arg(fileName);
}

class BlockFrame final : public QFrame
{
public:
    BlockFrame(QWidget* parent, Look look, QColor accent, QString dragId, DropHandler drop)
        : QFrame(parent), look_(std::move(look)), accent_(std::move(accent)), dragId_(std::move(dragId)),
          drop_(std::move(drop))
    {
        setAcceptDrops(static_cast<bool>(drop_));
        setMinimumHeight(look_.minHeight + (look_.notch ? 6 : 0));
        setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
        setFocusPolicy(Qt::ClickFocus);
        if (!dragId_.isEmpty()) setCursor(Qt::OpenHandCursor);
    }

    [[nodiscard]] const Look& BlockLook() const noexcept { return look_; }

    std::function<void()> clicked;
    std::function<void()> doubleClicked;
    /// Told when the pointer comes onto the block (true) or leaves it.
    std::function<void(bool)> hovered;

    /// Lets the creator drag this block to move what it heads around the
    /// canvas: `moved` gets how far the pointer went since the last call,
    /// `finished` is called once the button is let go.
    void EnableMoving(std::function<void(QPoint)> moved, std::function<void()> finished)
    {
        moved_ = std::move(moved);
        moveFinished_ = std::move(finished);
        setCursor(Qt::OpenHandCursor);
    }

protected:
    void paintEvent(QPaintEvent*) override { PaintBlock(*this, look_, accent_); }
    void enterEvent(QEnterEvent* event) override
    {
        if (hovered) hovered(true);
        QFrame::enterEvent(event);
    }
    void leaveEvent(QEvent* event) override
    {
        if (hovered) hovered(false);
        QFrame::leaveEvent(event);
    }
    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton)
        {
            pressed_ = event->position().toPoint();
            lastGlobal_ = event->globalPosition().toPoint();
            dragged_ = false;
        }
        QFrame::mousePressEvent(event);
    }
    void mouseMoveEvent(QMouseEvent* event) override
    {
        if (dragId_.isEmpty() && moved_ && (event->buttons() & Qt::LeftButton) &&
            (moving_ ||
                (event->position().toPoint() - pressed_).manhattanLength() >= QApplication::startDragDistance()))
        {
            // Global positions: the block moves with the pointer, so its own
            // coordinates would shift under it.
            if (!moving_) setCursor(Qt::ClosedHandCursor);
            moving_ = true;
            dragged_ = true;
            const auto global = event->globalPosition().toPoint();
            const auto delta = global - lastGlobal_;
            lastGlobal_ = global;
            if (!delta.isNull()) moved_(delta);
            return;
        }
        if (dragId_.isEmpty() || !(event->buttons() & Qt::LeftButton) ||
            (event->position().toPoint() - pressed_).manhattanLength() < QApplication::startDragDistance())
            return QFrame::mouseMoveEvent(event);
        dragged_ = true;
        StartDrag(*this, kBlockMime, dragId_, Qt::MoveAction, pressed_);
    }
    void mouseReleaseEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton && moving_)
        {
            moving_ = false;
            setCursor(Qt::OpenHandCursor);
            if (moveFinished_) moveFinished_();
        }
        if (event->button() == Qt::LeftButton && !dragged_ && clicked) clicked();
        QFrame::mouseReleaseEvent(event);
    }
    void mouseDoubleClickEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton && doubleClicked) doubleClicked();
    }
    void dragEnterEvent(QDragEnterEvent* event) override
    {
        if (!AcceptsDrop(*event->mimeData(), dragId_)) return;
        event->acceptProposedAction();
        SetHover(true);
    }
    void dragLeaveEvent(QDragLeaveEvent*) override { SetHover(false); }
    void dropEvent(QDropEvent* event) override
    {
        SetHover(false);
        event->acceptProposedAction();
        DeferDrop(*this, drop_, *event->mimeData());
    }

private:
    void SetHover(bool hover)
    {
        setProperty("sagaDropHover", hover);
        update();
    }

    Look look_;
    QColor accent_;
    QString dragId_;
    DropHandler drop_;
    QPoint pressed_;
    QPoint lastGlobal_;
    bool dragged_ = false;
    bool moving_ = false;
    std::function<void(QPoint)> moved_;
    std::function<void()> moveFinished_;
};

/// The end of a list of blocks: drop a block here to add it last.
class DropZone final : public QWidget
{
public:
    DropZone(QWidget* parent, bool empty, QColor accent, QColor hint, DropHandler drop)
        : QWidget(parent), empty_(empty), accent_(std::move(accent)), hint_(std::move(hint)), drop_(std::move(drop))
    {
        setAcceptDrops(true);
        setFixedSize(empty ? QSize(Z(170), Z(30)) : QSize(Z(150), Z(10)));
        if (empty) setToolTip(QStringLiteral("Drag a block here."));
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        if (empty_)
        {
            painter.setPen(QPen(hover_ ? accent_ : hint_, 1, Qt::DashLine));
            painter.drawRect(QRectF(0.5, 0.5, width() - 1, height() - 1));
            painter.setFont(SansFont(11, 500));
            painter.drawText(rect(), Qt::AlignCenter, QStringLiteral("drop blocks here"));
        }
        else if (hover_)
        {
            painter.fillRect(QRectF(0, 0, width(), 3), accent_);
        }
    }
    void dragEnterEvent(QDragEnterEvent* event) override
    {
        if (!AcceptsDrop(*event->mimeData(), {})) return;
        event->acceptProposedAction();
        hover_ = true;
        update();
    }
    void dragLeaveEvent(QDragLeaveEvent*) override
    {
        hover_ = false;
        update();
    }
    void dropEvent(QDropEvent* event) override
    {
        hover_ = false;
        event->acceptProposedAction();
        DeferDrop(*this, drop_, *event->mimeData());
    }

private:
    bool empty_ = false;
    bool hover_ = false;
    QColor accent_;
    QColor hint_;
    DropHandler drop_;
};

/// The canvas behind the blocks: a plain color with an optional dot grid.
class DotCanvas final : public QWidget
{
public:
    explicit DotCanvas(QWidget* parent) : QWidget(parent) { setAcceptDrops(true); }
    void SetColors(QColor fill, QColor dots, QColor accent)
    {
        if (fill_ == fill && dots_ == dots && accent_ == accent) return;
        fill_ = std::move(fill);
        dots_ = std::move(dots);
        accent_ = std::move(accent);
        update();
    }
    [[nodiscard]] const QColor& Fill() const noexcept { return fill_; }
    /// Where a block being dragged over the empty canvas would land, outlined.
    [[nodiscard]] QRect Landing() const noexcept { return landing_; }
    std::function<void()> clicked;
    /// Puts every stack back in the column; offered on a right-click.
    std::function<void()> tidyUp;
    /// Told how far the pointer went while the creator drags the empty
    /// canvas (or drags with the middle button), to scroll the view with it.
    std::function<void(QPoint)> panned;
    /// A palette block or a block let go on the empty canvas, and where.
    std::function<void(const QMimeData&, QPoint)> dropped;

protected:
    void contextMenuEvent(QContextMenuEvent* event) override
    {
        if (!tidyUp) return;
        QMenu menu(this);
        auto* tidy = menu.addAction(QStringLiteral("Tidy up blocks"));
        tidy->setObjectName(QStringLiteral("saga.blocks.tidy-up"));
        if (menu.exec(event->globalPos()) == tidy) QTimer::singleShot(0, this, tidyUp);
    }
    void paintEvent(QPaintEvent* event) override
    {
        QPainter painter(this);
        const auto area = event->rect();
        painter.fillRect(area, fill_);
        painter.setRenderHint(QPainter::Antialiasing);
        if (dots_.isValid())
        {
            painter.setPen(Qt::NoPen);
            painter.setBrush(dots_);
            for (int y = area.top() - area.top() % 16; y <= area.bottom() + 1; y += 16)
                for (int x = area.left() - area.left() % 16; x <= area.right() + 1; x += 16)
                    painter.drawEllipse(QPointF(x, y), 1.0, 1.0);
        }
        if (!landing_.isNull() && accent_.isValid())
        {
            auto shade = accent_;
            shade.setAlpha(28);
            painter.setBrush(shade);
            painter.setPen(QPen(accent_, 1, Qt::DashLine));
            painter.drawRoundedRect(QRectF(landing_).adjusted(0.5, 0.5, -0.5, -0.5), 4, 4);
        }
    }
    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton || event->button() == Qt::MiddleButton)
        {
            pressedAt_ = event->globalPosition().toPoint();
            lastAt_ = pressedAt_;
            panning_ = false;
            button_ = event->button();
            return;
        }
        QWidget::mousePressEvent(event);
    }
    void mouseMoveEvent(QMouseEvent* event) override
    {
        if (button_ == Qt::NoButton || !(event->buttons() & button_)) return QWidget::mouseMoveEvent(event);
        const auto at = event->globalPosition().toPoint();
        if (!panning_ && (at - pressedAt_).manhattanLength() < QApplication::startDragDistance()) return;
        if (!panning_) setCursor(Qt::ClosedHandCursor);
        panning_ = true;
        // Global positions: the canvas moves under the pointer as it scrolls.
        if (panned && at != lastAt_) panned(at - lastAt_);
        lastAt_ = at;
    }
    void dragEnterEvent(QDragEnterEvent* event) override
    {
        if (!Takes(*event->mimeData())) return;
        event->acceptProposedAction();
        ShowLanding(*event->mimeData(), event->position().toPoint());
    }
    void dragMoveEvent(QDragMoveEvent* event) override
    {
        if (!Takes(*event->mimeData())) return ShowLanding({}, {});
        event->acceptProposedAction();
        ShowLanding(*event->mimeData(), event->position().toPoint());
    }
    void dragLeaveEvent(QDragLeaveEvent*) override { ShowLanding({}, {}); }
    void dropEvent(QDropEvent* event) override
    {
        ShowLanding({}, {});
        if (!Takes(*event->mimeData())) return;
        event->acceptProposedAction();
        QTimer::singleShot(0, window(), [drop = dropped, copy = CopyMime(*event->mimeData()),
            at = event->position().toPoint()] { drop(*copy, at); });
    }
    void mouseReleaseEvent(QMouseEvent* event) override
    {
        if (event->button() != button_) return QWidget::mouseReleaseEvent(event);
        // A click without a drag chooses nothing, as before.
        if (!panning_ && button_ == Qt::LeftButton && clicked) clicked();
        if (panning_) unsetCursor();
        panning_ = false;
        button_ = Qt::NoButton;
    }

private:
    [[nodiscard]] bool Takes(const QMimeData& mime) const
    {
        return dropped && (AcceptsDrop(mime, {}) || mime.hasFormat(QString::fromLatin1(kEventMime)));
    }
    /// Outlines where the dragged block would land; nothing to clear it.
    void ShowLanding(const QMimeData& mime, QPoint at)
    {
        QRect landing;
        const auto size = ReadPoint(mime, kPictureMime);
        if (size.x() > 0 && size.y() > 0)
            landing = QRect(at - ReadPoint(mime, kHoldMime), QSize(size.x(), size.y()));
        if (landing.topLeft().x() < 0) landing.moveLeft(0);
        if (landing.topLeft().y() < 0) landing.moveTop(0);
        if (landing == landing_) return;
        update(landing_.adjusted(-2, -2, 2, 2));
        landing_ = landing;
        update(landing_.adjusted(-2, -2, 2, 2));
    }

    QColor fill_ = Qt::white;
    QColor dots_;
    QColor accent_;
    QRect landing_;
    QPoint pressedAt_;
    QPoint lastAt_;
    Qt::MouseButton button_ = Qt::NoButton;
    bool panning_ = false;
};

/// The property that pins a stack to a place on the canvas (a QPoint in
/// canvas coordinates). A widget without it flows down the left column.
constexpr const char* kFreePosition = "sagaFreePos";

/// Lays the canvas out the way Scratch does: a stack the creator dragged
/// stays where it was let go, and everything else flows down the column on
/// the left, one under the other.
class FreeStackLayout final : public QLayout
{
public:
    explicit FreeStackLayout(QWidget* parent) : QLayout(parent) {}
    /// Empty room kept past the right and bottom of the last stack, so a
    /// stack can always be dragged further out and the view scrolled past it.
    void SetRoom(QSize room)
    {
        if (room_ == room) return;
        room_ = room;
        invalidate();
        if (auto* canvas = parentWidget()) canvas->updateGeometry();
    }
    ~FreeStackLayout() override
    {
        while (auto* item = FreeStackLayout::takeAt(0)) delete item;
    }

    void addItem(QLayoutItem* item) override { items_.push_back(item); }
    [[nodiscard]] int count() const override { return static_cast<int>(items_.size()); }
    [[nodiscard]] QLayoutItem* itemAt(int index) const override
    {
        return index >= 0 && index < count() ? items_[static_cast<std::size_t>(index)] : nullptr;
    }
    QLayoutItem* takeAt(int index) override
    {
        if (index < 0 || index >= count()) return nullptr;
        auto* item = items_[static_cast<std::size_t>(index)];
        items_.erase(items_.begin() + index);
        return item;
    }
    [[nodiscard]] Qt::Orientations expandingDirections() const override { return {}; }
    [[nodiscard]] QSize sizeHint() const override { return Arrange(QPoint(0, 0), false); }
    [[nodiscard]] QSize minimumSize() const override { return sizeHint(); }
    void setGeometry(const QRect& rect) override
    {
        QLayout::setGeometry(rect);
        (void)Arrange(rect.topLeft(), true);
    }

private:
    /// Places the items (when `apply`) and returns the size that holds them all.
    QSize Arrange(QPoint origin, bool apply) const
    {
        const auto margins = contentsMargins();
        int y = margins.top();
        int right = 0;
        int bottom = 0;
        bool first = true;
        for (auto* item : items_)
        {
            if (item->isEmpty()) continue;
            const auto size = item->sizeHint();
            QPoint place;
            const auto* widget = item->widget();
            const auto pinned = widget ? widget->property(kFreePosition) : QVariant();
            if (pinned.isValid())
            {
                place = pinned.toPoint();
            }
            else
            {
                if (!first) y += spacing();
                first = false;
                place = QPoint(margins.left(), y);
                y += size.height();
            }
            if (apply) item->setGeometry(QRect(origin + place, size));
            right = std::max(right, place.x() + size.width());
            bottom = std::max(bottom, place.y() + size.height());
        }
        return {right + margins.right() + room_.width(), bottom + margins.bottom() + room_.height()};
    }

    std::vector<QLayoutItem*> items_;
    QSize room_;
};

inline void ClearLayout(QLayout* layout)
{
    while (auto* item = layout->takeAt(0))
    {
        if (auto* widget = item->widget())
        {
            // Out of the tree now, deleted once the event that rebuilt it is over.
            widget->hide();
            widget->setParent(nullptr);
            widget->deleteLater();
        }
        else if (auto* child = item->layout())
        {
            ClearLayout(child);
        }
        delete item;
    }
}

inline std::string ParentOf(const std::string& blockId)
{
    const auto cut = blockId.rfind('/');
    return cut == std::string::npos ? std::string{} : blockId.substr(0, cut);
}

inline int IndexOf(const std::string& blockId)
{
    const auto cut = blockId.rfind('/');
    if (cut == std::string::npos) return 0;
    try { return std::stoi(blockId.substr(cut + 1)); }
    catch (...) { return 0; }
}

inline QString EventLabel(const std::string& event)
{
    static const std::map<std::string, const char*> labels = {
        {"OnCreate", "When I appear"}, {"OnStart", "When the game starts"},
        {"OnUpdate", "Forever"}, {"OnDestroy", "When I am removed"},
        {"OnTouch", "When I touch something"}, {"OnTouchEnd", "When I stop touching something"},
        {"OnPausedUpdate", "While the game is paused"},
        {"OnClick", "When I am clicked"},
        {"OnPlayerJoined", "When a player joins"}, {"OnPlayerLeft", "When a player leaves"}};
    const auto found = labels.find(event);
    return found == labels.end() ? QString::fromStdString(event) : QString::fromLatin1(found->second);
}

/// A C# name as a game maker reads it: _targetHeight is Target Height,
/// maxHP2 is Max HP 2. A dotted path such as Self.Position stays as written.
inline QString ReadableName(const std::string& name)
{
    auto text = QString::fromStdString(name);
    if (text.contains(QLatin1Char('.')) || text.isEmpty()) return text;
    if (text.startsWith(QStringLiteral("m_"))) text.remove(0, 2);
    QStringList words;
    QString word;
    const auto flush = [&]
    {
        if (!word.isEmpty()) words << word;
        word.clear();
    };
    for (qsizetype at = 0; at < text.size(); ++at)
    {
        const QChar c = text[at];
        if (c == QLatin1Char('_')) { flush(); continue; }
        if (!word.isEmpty())
        {
            const QChar before = word.back();
            const bool next = at + 1 < text.size() && text[at + 1].isLower();
            if ((c.isUpper() && (before.isLower() || before.isDigit())) ||
                (c.isUpper() && before.isUpper() && next) ||
                (c.isDigit() != before.isDigit()))
                flush();
        }
        word += c;
    }
    flush();
    if (words.isEmpty()) return text;
    for (auto& part : words) part[0] = part[0].toUpper();
    return words.join(QLatin1Char(' '));
}

// What a part of the canvas shows, written out so two can be compared: when
// nothing a stack shows has changed, it stays as it is drawn. The C# lines
// are left out, so a stack whose lines only moved down the file is kept.
inline void Print(std::string& out, const std::string& text)
{
    out += text;
    out += '\x1f';
}
inline void Print(std::string& out, long long number) { Print(out, std::to_string(number)); }
inline void Print(std::string& out, const std::vector<BehaviorBlockToken>& tokens)
{
    Print(out, static_cast<long long>(tokens.size()));
    for (const auto& token : tokens)
    {
        Print(out, token.kind);
        Print(out, token.text);
        Print(out, token.slot);
    }
}
inline void Print(std::string& out, const std::vector<BehaviorBlockSlot>& inputs)
{
    Print(out, static_cast<long long>(inputs.size()));
    for (const auto& slot : inputs)
    {
        Print(out, slot.name);
        Print(out, slot.kind);
        Print(out, slot.value);
        Print(out, slot.editable);
        Print(out, slot.valueBlock);
        Print(out, slot.valueCondition);
        Print(out, static_cast<long long>(slot.valueWords.size()));
        for (const auto& [kind, text] : slot.valueWords)
        {
            Print(out, kind);
            Print(out, text);
        }
        Print(out, static_cast<long long>(slot.valueChoices.size()));
        for (const auto& choice : slot.valueChoices)
        {
            Print(out, choice.templateId);
            Print(out, choice.choice);
            Print(out, choice.code);
        }
        Print(out, static_cast<long long>(slot.valueParts.size()));
        for (const auto& part : slot.valueParts)
        {
            Print(out, part.start);
            Print(out, part.length);
            Print(out, part.kind);
        }
    }
}
inline void Print(std::string& out, const std::vector<BehaviorBlockScopeEntry>& scope)
{
    Print(out, static_cast<long long>(scope.size()));
    for (const auto& entry : scope)
    {
        Print(out, entry.name);
        Print(out, entry.type);
        Print(out, entry.kind);
    }
}
inline void Print(std::string& out, const std::vector<BehaviorBlock>& blocks)
{
    Print(out, static_cast<long long>(blocks.size()));
    for (const auto& block : blocks)
    {
        for (const auto* text : {&block.id, &block.templateId, &block.category, &block.label, &block.code,
                 &block.level, &block.note, &block.text})
            Print(out, *text);
        Print(out, block.words);
        Print(out, block.tokens);
        Print(out, block.inputs);
        Print(out, block.container);
        Print(out, block.scope);
        Print(out, static_cast<long long>(block.choices.size()));
        for (const auto& choice : block.choices)
        {
            Print(out, choice.templateId);
            Print(out, choice.choice);
            Print(out, choice.mark);
        }
        Print(out, static_cast<long long>(block.bodies.size()));
        for (const auto& body : block.bodies)
        {
            Print(out, body.key);
            Print(out, body.label);
            Print(out, body.id);
            Print(out, body.blocks);
        }
    }
}
inline void Print(std::string& out, const BehaviorBlockEvent& event)
{
    Print(out, event.id);
    Print(out, event.event);
    Print(out, event.label);
    Print(out, event.kind);
    Print(out, event.scope);
    Print(out, event.blocks);
}

/// The mark of a block's category before its words: a square in the Swiss
/// label, a small drawing in the code line.
inline void AddMarker(QHBoxLayout* row, QWidget* owner, const Look& look, int category, const char* picture, bool code)
{
    if (!look.marker.isValid()) return;
    // A look that marks the category with a small drawing gives that color
    // to the block's own picture instead: one drawing per block.
    if (look.glyph && picture && !code) return;
    row->addWidget(new Swatch(owner, look.marker, look.glyph ? 14 : 8,
        look.glyph ? QString::fromLatin1(kGlyphs[category]) : QString()));
    row->addSpacing(7);
}

/// The color of a block's picture: its category's, where the picture takes the place of the mark.
inline QColor PictureColor(const Look& look, const char* picture, bool code)
{
    return look.glyph && picture && !code && look.marker.isValid() ? look.marker : look.text;
}

inline const QString& DegreeSign()
{
    static const QString sign = QString::fromUtf8("\xC2\xB0");
    return sign;
}

/// What a number measures, read from its name. A number that names no
/// measure, such as x, y, z, a value or a list position, has no panel.
struct Measure
{
    enum Kind { None, Angle, Distance, Speed, Time, Percent, Amount, Count } kind = None;
    QString label; ///< The field's name in the panel: Angle, Distance, ...
    QString unit;
};

inline Measure MeasureOfName(QString name)
{
    name = name.toLower();
    const auto has = [&name](std::initializer_list<const char*> words)
    {
        for (const char* word : words)
            if (name.contains(QLatin1String(word))) return true;
        return false;
    };
    if (has({"degree", "angle", "direction", "rotation", "turn", "heading"}))
        return {Measure::Angle, QStringLiteral("Angle"), DegreeSign()};
    if (has({"speed", "velocity"})) return {Measure::Speed, QStringLiteral("Speed"), QStringLiteral("m/s")};
    if (has({"meter", "distance", "height", "range", "radius", "reach", "lift"}))
        return {Measure::Distance, QStringLiteral("Distance"), QStringLiteral("m")};
    if (has({"second", "time", "delay", "duration", "wait", "cooldown"}))
        return {Measure::Time, QStringLiteral("Time"), QStringLiteral("s")};
    if (has({"percent"})) return {Measure::Percent, QStringLiteral("Size"), QStringLiteral("%")};
    if (name == QLatin1String("amount")) return {Measure::Amount, QStringLiteral("Amount"), {}};
    if (name == QLatin1String("times")) return {Measure::Count, QStringLiteral("Times"), QStringLiteral("times")};
    return {};
}

/// The measure of a block's input, or of a variable's starting value.
inline Measure SlotMeasure(const BehaviorBlocksProjection& projection, const std::string& ownerId, int slot)
{
    if (const auto* block = FindBehaviorBlock(projection, ownerId))
    {
        if (slot < 0 || slot >= static_cast<int>(block->inputs.size())) return {};
        const auto& input = block->inputs[slot];
        if (input.kind != "Number" && input.kind != "Rate") return {};
        return MeasureOfName(QString::fromStdString(input.name));
    }
    for (const auto& type : projection.behaviors)
        for (const auto& variable : type.variables)
            if (variable.id == ownerId)
            {
                const bool numeric = slot >= 0 && slot < static_cast<int>(variable.inputs.size()) &&
                    (variable.inputs[slot].kind == "Number" || variable.inputs[slot].kind == "Rate");
                return numeric ? MeasureOfName(QString::fromStdString(variable.name)) : Measure{};
            }
    return {};
}

} // namespace SagaEditor::BehaviorBlocksCanvasDetail
