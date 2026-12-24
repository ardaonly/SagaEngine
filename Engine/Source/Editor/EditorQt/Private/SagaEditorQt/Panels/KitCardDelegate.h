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
/// What a part comes with, as a word ("READY", "SETTINGS", "PART"): a
/// narrow card shows it in place of the short line.
constexpr int kKitCardTagRole = Qt::UserRole + 41;

class KitCardDelegate final : public QStyledItemDelegate
{
public:
    explicit KitCardDelegate(QObject* parent = nullptr);

    /// The size every card takes, including the gap around it.
    static QSize CardSize();
    /// The narrow card's size, so three fit side by side in a column
    /// beside the scene.
    static QSize CompactCardSize();

    /// Draws the narrow cards: a smaller picture, the name and the tag.
    void SetCompact(bool compact) noexcept { compact_ = compact; }
    [[nodiscard]] bool Compact() const noexcept { return compact_; }

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override;
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override;

private:
    bool compact_ = false;
};

} // namespace SagaEditor
