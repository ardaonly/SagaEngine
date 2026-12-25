// SPDX-License-Identifier: MPL-2.0
/// @file KitCardDelegate.cpp
/// @brief Kit cards as in the editor design.

#include "KitCardDelegate.h"

#include <QApplication>
#include <QFontMetrics>
#include <QListView>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace SagaEditor
{
namespace
{
constexpr int kCardWidth = 120;
constexpr int kCardHeight = 92;
constexpr int kGap = 6;
constexpr int kIcon = 36;
constexpr int kCompactWidth = 84;
constexpr int kCompactHeight = 84;
constexpr int kCompactIcon = 30;
constexpr int kHeaderHeight = 28;
constexpr int kStripHeaderWidth = 92;

QColor Mix(const QColor& a, const QColor& b, qreal t)
{
    return QColor::fromRgbF(a.redF() + (b.redF() - a.redF()) * t,
                            a.greenF() + (b.greenF() - a.greenF()) * t,
                            a.blueF() + (b.blueF() - a.blueF()) * t);
}
} // namespace

KitCardDelegate::KitCardDelegate(QObject* parent) : QStyledItemDelegate(parent) {}

QSize KitCardDelegate::CardSize()
{
    return {kCardWidth + kGap, kCardHeight + kGap};
}

QSize KitCardDelegate::CompactCardSize()
{
    return {kCompactWidth + kGap, kCompactHeight + kGap};
}

QSize KitCardDelegate::sizeHint(const QStyleOptionViewItem&, const QModelIndex& index) const
{
    if (index.data(kKitCardHeaderRole).toBool()) return HeaderSize();
    return compact_ ? CompactCardSize() : CardSize();
}

QSize KitCardDelegate::HeaderSize() const
{
    const QSize card = compact_ ? CompactCardSize() : CardSize();
    const auto* view = qobject_cast<const QListView*>(parent());
    if (view && view->isWrapping())
        return {std::max(card.width(), view->viewport()->width() - 2), kHeaderHeight};
    return {kStripHeaderWidth, card.height()};
}

void KitCardDelegate::PaintHeader(QPainter* painter, const QStyleOptionViewItem& option,
                                  const QModelIndex& index) const
{
    painter->save();
    const QPalette& palette = option.palette;
    const QColor text = palette.color(QPalette::WindowText);
    const QColor muted = Mix(text, palette.color(QPalette::Base), 0.45);
    const QColor line = Mix(text, palette.color(QPalette::Base), 0.85);
    QFont titleFont = option.font;
    titleFont.setPixelSize(10);
    titleFont.setWeight(QFont::DemiBold);
    titleFont.setLetterSpacing(QFont::AbsoluteSpacing, 0.8);
    titleFont.setCapitalization(QFont::AllUppercase);
    QFont countFont = option.font;
    countFont.setPixelSize(10);
    const QString title = index.data(Qt::DisplayRole).toString();
    const int count = index.data(kKitCardCountRole).toInt();
    const QRect area = option.rect.adjusted(kGap / 2 + 2, 0, -kGap / 2, 0);
    const auto* view = qobject_cast<const QListView*>(parent());
    if (view && view->isWrapping())
    {
        // A title over the row, a count after it and a hairline to the end.
        painter->setFont(titleFont);
        painter->setPen(text);
        const QFontMetrics titleMetrics(titleFont);
        const int baseline = area.bottom() - 7;
        painter->drawText(area.left(), baseline, title);
        int x = area.left() + titleMetrics.horizontalAdvance(title) + 8;
        if (count > 0)
        {
            painter->setFont(countFont);
            painter->setPen(muted);
            const QString number = QString::number(count);
            painter->drawText(x, baseline, number);
            x += QFontMetrics(countFont).horizontalAdvance(number) + 8;
        }
        painter->setPen(QPen(line, 1));
        const int middle = baseline - titleMetrics.ascent() / 2 + 1;
        if (x < area.right()) painter->drawLine(x, middle, area.right(), middle);
    }
    else
    {
        // A narrow label in front of its cards, with a line at its left.
        painter->setPen(QPen(line, 1));
        painter->drawLine(area.left(), area.top() + 10, area.left(), area.bottom() - 10);
        const QRect words = area.adjusted(8, 10, -2, -10);
        painter->setFont(titleFont);
        painter->setPen(text);
        painter->drawText(words, Qt::AlignLeft | Qt::AlignVCenter | Qt::TextWordWrap, title);
        if (count > 0)
        {
            painter->setFont(countFont);
            painter->setPen(muted);
            painter->drawText(words, Qt::AlignLeft | Qt::AlignBottom, QString::number(count));
        }
    }
    painter->restore();
}

void KitCardDelegate::paint(QPainter* painter, const QStyleOptionViewItem& option,
                            const QModelIndex& index) const
{
    if (index.data(kKitCardHeaderRole).toBool())
    {
        PaintHeader(painter, option, index);
        return;
    }
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, false);
    const QPalette& palette = option.palette;
    const QRect card = QRect(option.rect.topLeft() + QPoint(kGap / 2, kGap / 2),
                             compact_ ? QSize(kCompactWidth, kCompactHeight)
                                      : QSize(kCardWidth, kCardHeight));
    const int iconSize = compact_ ? kCompactIcon : kIcon;
    const bool selected = option.state.testFlag(QStyle::State_Selected);
    const bool hovered = option.state.testFlag(QStyle::State_MouseOver);
    // Saga blue marks the chosen card, as everywhere else in the editor.
    const QColor accent(QStringLiteral("#1F5EFF"));
    const QColor text = palette.color(QPalette::WindowText);
    const QColor surface = palette.color(QPalette::Base);
    const QColor muted = Mix(text, surface, 0.45);
    const QColor line = Mix(text, surface, 0.85);

    if (selected)
    {
        painter->fillRect(card, Mix(accent, surface, 0.88));
        painter->setPen(QPen(accent, 1));
        painter->drawRect(card.adjusted(0, 0, -1, -1));
    }
    else if (hovered)
    {
        painter->setPen(QPen(line, 1));
        painter->drawRect(card.adjusted(0, 0, -1, -1));
    }

    if (index.data(kKitCardFavoriteRole).toBool())
    {
        // A small filled star in the card's top right corner.
        const qreal radius = compact_ ? 4.5 : 5.5;
        const QPointF centre(card.right() - radius - 5, card.top() + radius + 5);
        QPainterPath star;
        for (int point = 0; point < 10; ++point)
        {
            const qreal angle = -std::numbers::pi / 2 + point * std::numbers::pi / 5;
            const qreal reach = point % 2 == 0 ? radius : radius * 0.45;
            const QPointF at(centre.x() + std::cos(angle) * reach, centre.y() + std::sin(angle) * reach);
            if (point == 0) star.moveTo(at);
            else star.lineTo(at);
        }
        star.closeSubpath();
        painter->setRenderHint(QPainter::Antialiasing, true);
        painter->fillPath(star, QColor(QStringLiteral("#E8A400")));
        painter->setRenderHint(QPainter::Antialiasing, false);
    }

    const QIcon icon = qvariant_cast<QIcon>(index.data(Qt::DecorationRole));
    const QRect iconRect(card.center().x() - iconSize / 2, card.top() + (compact_ ? 9 : 10),
                         iconSize, iconSize);
    icon.paint(painter, iconRect, Qt::AlignCenter, QIcon::Normal);

    const QString name = index.data(Qt::DisplayRole).toString();
    const QString tag = index.data(kKitCardTagRole).toString();
    // A narrow card has room for one more line: the tag says what the part
    // comes with, and the short line waits in the tooltip.
    const QString tagline = compact_ && !tag.isEmpty() ? tag : index.data(kKitCardTaglineRole).toString();
    QFont nameFont = option.font;
    nameFont.setPixelSize(compact_ ? 12 : 13);
    nameFont.setWeight(QFont::DemiBold);
    QFont lineFont = option.font;
    lineFont.setPixelSize(compact_ ? 9 : 11);
    if (compact_)
    {
        lineFont.setWeight(QFont::DemiBold);
        lineFont.setLetterSpacing(QFont::AbsoluteSpacing, 0.6);
    }
    const QRect textArea = card.adjusted(compact_ ? 3 : 6, 0, compact_ ? -3 : -6, 0);
    const QFontMetrics nameMetrics(nameFont);
    const QFontMetrics lineMetrics(lineFont);
    const int nameTop = iconRect.bottom() + (compact_ ? 6 : 8);
    painter->setFont(nameFont);
    painter->setPen(text);
    painter->drawText(QRect(textArea.left(), nameTop, textArea.width(), nameMetrics.height()),
                      Qt::AlignHCenter | Qt::AlignVCenter,
                      nameMetrics.elidedText(name, Qt::ElideRight, textArea.width()));
    if (!tagline.isEmpty())
    {
        painter->setFont(lineFont);
        painter->setPen(muted);
        painter->drawText(QRect(textArea.left(), nameTop + nameMetrics.height() + 1,
                                textArea.width(), lineMetrics.height()),
                          Qt::AlignHCenter | Qt::AlignVCenter,
                          lineMetrics.elidedText(tagline, Qt::ElideRight, textArea.width()));
    }
    painter->restore();
}

} // namespace SagaEditor
