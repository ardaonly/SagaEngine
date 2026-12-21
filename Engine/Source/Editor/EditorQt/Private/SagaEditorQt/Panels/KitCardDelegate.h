// SPDX-License-Identifier: MPL-2.0
/// @file KitCardDelegate.h
/// @brief Draws a Kit card as in the editor design: a picture, the part's
///        name and what it does in a few words.

#pragma once

#include <QStyledItemDelegate>

namespace SagaEditor
{

/// The card's short line ("Opens on approach") sits in this item role.
constexpr int kKitCardTaglineRole = Qt::UserRole + 40;

class KitCardDelegate final : public QStyledItemDelegate
{
public:
    explicit KitCardDelegate(QObject* parent = nullptr);

    /// The size every card takes, including the gap around it.
    static QSize CardSize();

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override;
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override;
};

} // namespace SagaEditor
