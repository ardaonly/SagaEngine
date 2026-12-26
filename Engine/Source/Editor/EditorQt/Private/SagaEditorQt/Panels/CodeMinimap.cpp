// SPDX-License-Identifier: MPL-2.0
/// @file CodeMinimap.cpp
/// @brief The file in miniature beside the code.

#include "SagaEditorQt/Panels/CodeMinimap.h"

#include <QApplication>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextLayout>
#include <QWheelEvent>

#include <algorithm>

namespace SagaEditor
{
namespace
{
constexpr int kWidth = 96;
constexpr int kMargin = 6;
/// Characters past this column are not drawn; long lines stop at the edge.
constexpr int kColumns = kWidth - 2 * kMargin;
} // namespace

CodeMinimap::CodeMinimap(QPlainTextEdit* editor, QWidget* parent)
    : QWidget(parent), editor_(editor)
{
    setObjectName(QStringLiteral("CodeMinimap"));
    setAccessibleName(QStringLiteral("Code overview"));
    setToolTip(QStringLiteral("The whole file. Click or drag to scroll."));
    setFixedWidth(kWidth);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_OpaquePaintEvent, true);
    if (!editor) return;
    const auto repaint = [this] { update(); };
    QObject::connect(editor->verticalScrollBar(), &QScrollBar::valueChanged, this, repaint);
    QObject::connect(editor->verticalScrollBar(), &QScrollBar::rangeChanged, this, repaint);
    QObject::connect(editor, &QPlainTextEdit::textChanged, this, repaint);
    QObject::connect(editor, &QPlainTextEdit::cursorPositionChanged, this, repaint);
}

QSize CodeMinimap::sizeHint() const
{
    return {kWidth, 120};
}

int CodeMinimap::VisibleLines() const
{
    if (!editor_) return 1;
    const int spacing = std::max(1, editor_->fontMetrics().lineSpacing());
    return std::max(1, editor_->viewport()->height() / spacing);
}

int CodeMinimap::FirstMappedLine() const
{
    if (!editor_) return 0;
    const int lines = editor_->document()->blockCount();
    const int shown = std::max(1, height() / kLineHeight);
    if (lines <= shown) return 0;
    // As the code scrolls from its top to its end, the map slides from its
    // first line to its last, so the part in view is always in the map.
    const QScrollBar* bar = editor_->verticalScrollBar();
    const int range = std::max(1, bar->maximum());
    return static_cast<int>(static_cast<long long>(lines - shown) * bar->value() / range);
}

int CodeMinimap::LineAt(int y) const
{
    if (!editor_) return 0;
    const int lines = editor_->document()->blockCount();
    return std::clamp(FirstMappedLine() + y / kLineHeight, 0, std::max(0, lines - 1));
}

void CodeMinimap::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    const QPalette colors = editor_ ? editor_->palette() : palette();
    painter.fillRect(rect(), colors.color(QPalette::Base));
    QColor edge = colors.color(QPalette::Text);
    edge.setAlphaF(0.10);
    painter.fillRect(QRect(0, 0, 1, height()), edge);
    if (!editor_) return;

    const int first = FirstMappedLine();
    const int last = first + height() / kLineHeight + 1;
    const QColor plain = colors.color(QPalette::Text);
    const int caret = editor_->textCursor().blockNumber();
    QTextBlock block = editor_->document()->findBlockByNumber(first);
    for (int line = first; block.isValid() && line <= last; ++line, block = block.next())
    {
        const int y = (line - first) * kLineHeight;
        if (line == caret)
        {
            QColor mark = colors.color(QPalette::Highlight);
            mark.setAlphaF(0.35);
            painter.fillRect(QRect(1, y, width() - 1, kLineHeight), mark);
        }
        const QString text = block.text();
        const auto formats = block.layout() ? block.layout()->formats() : QList<QTextLayout::FormatRange>{};
        int column = 0;
        for (int at = 0; at < text.size() && column < kColumns; ++at)
        {
            const QChar character = text.at(at);
            if (character == QLatin1Char('\t'))
            {
                column += 4 - column % 4;
                continue;
            }
            if (character.isSpace())
            {
                ++column;
                continue;
            }
            // A run of characters of one color is one stroke.
            QColor color = plain;
            int end = at + 1;
            for (const auto& range : formats)
                if (at >= range.start && at < range.start + range.length)
                {
                    if (range.format.hasProperty(QTextFormat::ForegroundBrush))
                        color = range.format.foreground().color();
                    end = std::min<int>(range.start + range.length, static_cast<int>(text.size()));
                    break;
                }
            int stop = at;
            while (stop < end && !text.at(stop).isSpace()) ++stop;
            const int length = std::min(stop - at, kColumns - column);
            color.setAlphaF(0.75);
            painter.fillRect(QRect(kMargin + column, y, length, kLineHeight - 1 > 0 ? kLineHeight - 1 : 1), color);
            column += stop - at;
            at = stop - 1;
        }
    }

    // The part of the file in view.
    const int top = (editor_->verticalScrollBar()->value() - first) * kLineHeight;
    QColor view = colors.color(QPalette::Text);
    view.setAlphaF(dragging_ || underMouse() ? 0.16 : 0.09);
    painter.fillRect(QRect(1, top, width() - 1, VisibleLines() * kLineHeight), view);
}

void CodeMinimap::ScrollTo(int y)
{
    if (!editor_) return;
    QScrollBar* bar = editor_->verticalScrollBar();
    bar->setValue(std::clamp(LineAt(y) - VisibleLines() / 2, bar->minimum(), bar->maximum()));
}

void CodeMinimap::mousePressEvent(QMouseEvent* event)
{
    if (event->button() != Qt::LeftButton) return QWidget::mousePressEvent(event);
    dragging_ = true;
    ScrollTo(static_cast<int>(event->position().y()));
    event->accept();
}

void CodeMinimap::mouseMoveEvent(QMouseEvent* event)
{
    if (!dragging_) return QWidget::mouseMoveEvent(event);
    ScrollTo(static_cast<int>(event->position().y()));
    event->accept();
}

void CodeMinimap::mouseReleaseEvent(QMouseEvent* event)
{
    if (!dragging_) return QWidget::mouseReleaseEvent(event);
    dragging_ = false;
    update();
    event->accept();
}

void CodeMinimap::wheelEvent(QWheelEvent* event)
{
    // The wheel over the map scrolls the code, as it does over the code.
    if (editor_) QApplication::sendEvent(editor_->viewport(), event);
}

} // namespace SagaEditor
