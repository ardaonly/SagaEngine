// SPDX-License-Identifier: MPL-2.0
/// @file KitCardDelegate.cpp
/// @brief Kit cards as in the editor design.

#include "KitCardDelegate.h"

#include <QApplication>
#include <QFontMetrics>
#include <QPainter>
#include <QPalette>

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

QSize KitCardDelegate::sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const
{
    return compact_ ? CompactCardSize() : CardSize();
}

void KitCardDelegate::paint(QPainter* painter, const QStyleOptionViewItem& option,
                            const QModelIndex& index) const
{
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
