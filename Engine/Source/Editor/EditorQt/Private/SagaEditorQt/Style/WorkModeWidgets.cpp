// SPDX-License-Identifier: MPL-2.0
/// @file WorkModeWidgets.cpp
/// @brief Work mode icon, layout drawing and home page card.

#include "SagaEditorQt/WorkModeWidgets.h"

#include "SagaEditorQt/EditorStyle.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QVBoxLayout>

#include <algorithm>
#include <unordered_set>
#include <utility>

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

WorkModeLayout VisibleWorkModeLayout(const EditorWorkMode& mode)
{
    const std::unordered_set<std::string> visible(mode.defaultVisiblePanels.begin(),
                                                  mode.defaultVisiblePanels.end());
    WorkModeLayout result;
    for (const WorkModeDockGroup& group : mode.layout.groups)
    {
        WorkModeDockGroup shown = group;
        shown.panels.clear();
        for (const std::string& panel : group.panels)
            if (visible.contains(panel))
                shown.panels.push_back(panel);
        if (!shown.panels.empty())
            result.groups.push_back(std::move(shown));
    }
    return result;
}

// ─── Layout drawing ───────────────────────────────────────────────────────────

WorkModeLayoutPreview::WorkModeLayoutPreview(WorkModeLayout layout, QWidget* parent)
    : QWidget(parent), layout_(std::move(layout))
{
    setObjectName(QStringLiteral("SagaWorkModeLayoutPreview"));
    setMinimumSize(160, 90);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

void WorkModeLayoutPreview::SetLayout(WorkModeLayout layout)
{
    layout_ = std::move(layout);
    update();
}

QSize WorkModeLayoutPreview::sizeHint() const
{
    return {200, 112};
}

void WorkModeLayoutPreview::paintEvent(QPaintEvent* /*event*/)
{
    // Sizes in a mode's layout are pixels of a 1280 x 760 editor window.
    constexpr qreal kWindowWidth = 1280.0;
    constexpr qreal kWindowHeight = 760.0;
    constexpr qreal kGap = 2.0;

    QPainter painter(this);
    const QPalette colors = palette();
    const QColor line = colors.color(QPalette::Mid);
    const QColor panel = colors.color(QPalette::AlternateBase);
    const QColor scene = colors.color(QPalette::Base);
    const QColor current = colors.color(QPalette::Highlight);
    QColor otherTab = colors.color(QPalette::Text);
    otherTab.setAlphaF(0.35);

    const QRectF frame = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    painter.setPen(line);
    painter.setBrush(colors.color(QPalette::Window));
    painter.drawRect(frame);

    const qreal toolbarHeight = std::max<qreal>(6.0, frame.height() * 0.1);
    const QRectF toolbar(frame.left() + kGap, frame.top() + kGap,
                         frame.width() - 2 * kGap, toolbarHeight - kGap);
    painter.fillRect(toolbar, panel);
    const QRectF body(frame.left() + kGap, frame.top() + toolbarHeight + kGap,
                      frame.width() - 2 * kGap, frame.height() - toolbarHeight - 2 * kGap);

    const auto find = [this](const char* area) -> const WorkModeDockGroup*
    {
        for (const WorkModeDockGroup& group : layout_.groups)
            if (group.area == area && !group.panels.empty())
                return &group;
        return nullptr;
    };
    const WorkModeDockGroup* left = find("left");
    const WorkModeDockGroup* right = find("right");
    const WorkModeDockGroup* bottom = find("bottom");
    const WorkModeDockGroup* strip = find("bottom_strip");

    const auto width = [&body](const WorkModeDockGroup* group)
    { return group ? body.width() * group->size / kWindowWidth : 0.0; };
    const auto height = [&body](const WorkModeDockGroup* group)
    { return group ? body.height() * group->size / kWindowHeight : 0.0; };

    const qreal leftWidth = width(left);
    const qreal rightWidth = width(right);
    const qreal stripHeight = height(strip);
    const qreal bottomHeight = height(bottom);
    const qreal centerLeft = body.left() + (left ? leftWidth + kGap : 0.0);
    const qreal centerRight = body.right() - (right ? rightWidth + kGap : 0.0);
    const qreal centerWidth = std::max<qreal>(0.0, centerRight - centerLeft);

    const auto drawGroup = [&](const WorkModeDockGroup* group, const QRectF& area)
    {
        if (!group || area.width() < 2 || area.height() < 2)
            return;
        painter.setPen(Qt::NoPen);
        painter.fillRect(area, panel);
        // One tick per tab; the first is the tab that is open.
        const qreal count = static_cast<qreal>(group->panels.size());
        const qreal tick = std::clamp((area.width() - 4.0) / count - 2.0, 2.0, 12.0);
        for (std::size_t index = 0; index < group->panels.size(); ++index)
            painter.fillRect(QRectF(area.left() + 2.0 + index * (tick + 2.0),
                                    area.top() + 2.0, tick, 2.5),
                             index == 0 ? current : otherTab);
    };

    qreal sceneBottom = body.bottom();
    if (strip)
    {
        drawGroup(strip, QRectF(centerLeft, body.bottom() - stripHeight,
                                centerWidth, stripHeight));
        sceneBottom -= stripHeight + kGap;
    }
    if (bottom)
    {
        drawGroup(bottom, QRectF(centerLeft, sceneBottom - bottomHeight,
                                 centerWidth, bottomHeight));
        sceneBottom -= bottomHeight + kGap;
    }
    drawGroup(left, QRectF(body.left(), body.top(), leftWidth, body.height()));
    drawGroup(right, QRectF(body.right() - rightWidth, body.top(),
                            rightWidth, body.height()));
    painter.fillRect(QRectF(centerLeft, body.top(), centerWidth,
                            std::max<qreal>(0.0, sceneBottom - body.top())), scene);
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

    auto* header = new QHBoxLayout();
    header->setSpacing(10);
    auto* icon = new QLabel(card);
    icon->setObjectName(QStringLiteral("SagaWorkModeCardIcon"));
    icon->setPixmap(MakeEditorIcon(WorkModeIcon(mode.iconRole), EditorIconSurface::Theme,
                                   EditorIconColor::Category, 32).pixmap(32, 32));
    icon->setFixedSize(32, 32);
    header->addWidget(icon);
    auto* name = new QLabel(QString::fromStdString(
        mode.shortName.empty() ? mode.displayName : mode.shortName), card);
    name->setObjectName(QStringLiteral("SagaWorkModeCardName"));
    SetStyleRole(name, "modeName");
    header->addWidget(name, 1);
    column->addLayout(header);

    column->addSpacing(2);
    for (const std::string& highlight : mode.highlights)
        column->addWidget(CardLabel(QStringLiteral("•  ") + QString::fromStdString(highlight),
                                    "modeBullet", card));
    column->addSpacing(6);
    column->addWidget(new WorkModeLayoutPreview(VisibleWorkModeLayout(mode), card));
    column->addStretch(1);

    // The whole card is one button: its contents never take the click.
    for (QWidget* child : card->findChildren<QWidget*>())
        child->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    return card;
}

} // namespace SagaEditor
