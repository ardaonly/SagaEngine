// SPDX-License-Identifier: MPL-2.0
/// @file WorkModeWidgets.cpp
/// @brief Work mode icon and home page card.

#include "SagaEditorQt/WorkModeWidgets.h"

#include "SagaEditorQt/EditorStyle.h"

#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

namespace SagaEditor
{

EditorIcon WorkModeIcon(const std::string& iconRole) noexcept
{
    if (iconRole == "full")
        return EditorIcon::ModeFull;
    if (iconRole == "balanced")
        return EditorIcon::ModeBalanced;
    return EditorIcon::ModeQuick;
}

// ─── Home page card ───────────────────────────────────────────────────────────

namespace
{
/// A push button whose size comes from the layout inside it.
class WorkModeCard final : public QPushButton
{
public:
    using QPushButton::QPushButton;

    [[nodiscard]] QSize sizeHint() const override
    {
        return layout() ? layout()->totalSizeHint() : QPushButton::sizeHint();
    }
    [[nodiscard]] QSize minimumSizeHint() const override
    {
        return layout() ? layout()->totalMinimumSize() : QPushButton::minimumSizeHint();
    }
    [[nodiscard]] bool hasHeightForWidth() const override
    {
        return layout() && layout()->hasHeightForWidth();
    }
    [[nodiscard]] int heightForWidth(int width) const override
    {
        return layout() ? layout()->totalHeightForWidth(width)
                        : QPushButton::heightForWidth(width);
    }
};

QLabel* CardLabel(const QString& text, const char* role, QWidget* parent)
{
    auto* label = new QLabel(text, parent);
    label->setWordWrap(true);
    SetStyleRole(label, role);
    return label;
}
} // namespace

QPushButton* MakeWorkModeCard(const EditorWorkMode& mode, QWidget* parent)
{
    auto* card = new WorkModeCard(parent);
    card->setCheckable(true);
    card->setCursor(Qt::PointingHandCursor);
    card->setProperty("modeId", QString::fromStdString(mode.id));
    card->setAccessibleName(QString::fromStdString(mode.displayName));
    card->setAccessibleDescription(QString::fromStdString(mode.tagline));
    card->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    card->setMinimumWidth(240);
    SetButtonKind(card, "modeCard");

    auto* column = new QVBoxLayout(card);
    column->setContentsMargins(16, 16, 16, 16);
    column->setSpacing(6);

    // The icon is the card's picture: large, above the name.
    constexpr int kIconSize = 48;
    auto* icon = new QLabel(card);
    icon->setObjectName(QStringLiteral("SagaWorkModeCardIcon"));
    icon->setPixmap(MakeEditorIcon(WorkModeIcon(mode.iconRole), EditorIconSurface::Theme,
                                   EditorIconColor::Category, kIconSize)
                        .pixmap(kIconSize, kIconSize));
    icon->setFixedSize(kIconSize, kIconSize);
    column->addWidget(icon);
    column->addSpacing(6);
    auto* name = new QLabel(QString::fromStdString(
        mode.shortName.empty() ? mode.displayName : mode.shortName), card);
    name->setObjectName(QStringLiteral("SagaWorkModeCardName"));
    SetStyleRole(name, "modeName");
    column->addWidget(name);

    column->addSpacing(2);
    for (const std::string& highlight : mode.highlights)
    {
        auto* bullet = CardLabel(QStringLiteral("•  ") + QString::fromStdString(highlight),
                                 "modeBullet", card);
        bullet->setObjectName(QStringLiteral("SagaWorkModeCardBullet"));
        column->addWidget(bullet);
    }
    column->addStretch(1);

    // The whole card is one button: its contents never take the click.
    for (QWidget* child : card->findChildren<QWidget*>())
        child->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    return card;
}

} // namespace SagaEditor
