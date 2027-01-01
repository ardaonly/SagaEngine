// SPDX-License-Identifier: MPL-2.0
/// @file BehaviorBlocksCanvasPalette.cpp
/// @brief The block canvas: its colours and chips, and the palette of blocks to
///        add.

#include "SagaEditorQt/Panels/BehaviorBlocksCanvas.h"
#include "SagaEditorQt/Panels/BehaviorBlocksCanvasLook.h"
#include "SagaEditorQt/Panels/BehaviorBlocksCanvasWidgets.h"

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
namespace SagaEditor
{
using namespace BehaviorBlocksCanvasDetail;

namespace
{
constexpr const char* kCategoryNames[kCategoryCount] = {
    "Events", "Control", "Motion", "Looks", "Sensing", "Operators", "Game", "Variables", "Lists", "Physics", "C#"};

/// The words of a palette block, in a box that puts them on a second line
/// when the list is narrower than the sentence. Clicks and drags go through
/// to the block.
std::pair<QWidget*, WrapLayout*> WordsBox(QWidget* owner)
{
    auto* box = new QWidget(owner);
    box->setObjectName(QStringLiteral("SagaBlocksPaletteWords"));
    box->setAttribute(Qt::WA_TransparentForMouseEvents);
    QSizePolicy policy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    policy.setHeightForWidth(true);
    box->setSizePolicy(policy);
    auto* words = new WrapLayout(box);
    words->setContentsMargins(0, 7, 0, 7);
    words->setSpacing(7);
    words->SetLineSpacing(5);
    words->SetCentered(true);
    return {box, words};
}

// A container block in the palette is drawn whole, as it will sit on the
// canvas: its top, an arm down the left with an open mouth beside it for
// the blocks it holds, a short bar between two mouths and a foot.
constexpr int kMouthArm = 16;
constexpr int kMouth = 14;
constexpr int kMouthBar = 24;
constexpr int kMouthFoot = 14;
constexpr int kMouthNarrow = 132;

/// The height under a container's top: its mouths, the bars between them and its foot.
int MouthsHeight(int mouths)
{
    return mouths <= 0 ? 0 : mouths * kMouth + (mouths - 1) * kMouthBar + kMouthFoot;
}

void PaintContainer(QWidget& widget, const Look& look, int mouths, const QString& between)
{
    QPainter painter(&widget);
    painter.setRenderHint(QPainter::Antialiasing);
    const qreal notch = look.notch ? 6 : 0;
    const qreal width = widget.width();
    const qreal narrow = std::min<qreal>(width, kMouthNarrow);
    const qreal top = widget.height() - notch - MouthsHeight(mouths);
    const QPointF half = look.border.isValid() ? QPointF(0.5, 0.5) : QPointF();
    const auto piece = [&](QRectF area, Radii radius)
    { return RoundedPath(area.adjusted(half.x(), half.y(), -half.x(), -half.y()), radius); };
    auto shape = piece(QRectF(0, 0, width, top), look.radius);
    std::vector<QRectF> bars;
    qreal y = top;
    for (int index = 0; index < mouths; ++index)
    {
        // The arm reaches into the part above and below so the joins are square.
        shape = shape.united(piece(QRectF(0, y - 8, kMouthArm, kMouth + 16), {}));
        y += kMouth;
        const qreal height = index + 1 < mouths ? kMouthBar : kMouthFoot;
        bars.emplace_back(0, y, narrow, height);
        shape = shape.united(piece(bars.back(), look.radius));
        y += height;
    }
    shape = shape.simplified();
    painter.fillPath(shape, look.fill);
    if (look.notch) painter.fillPath(RoundedPath(QRectF(20, y - 1, 20, 7), {0, 0, 5, 5}), look.fill);
    if (look.border.isValid())
    {
        painter.setPen(QPen(look.border, 1));
        painter.drawPath(shape);
    }
    if (between.isEmpty()) return;
    painter.setPen(look.text);
    painter.setFont(SansFont(13, 700));
    for (std::size_t index = 0; index + 1 < bars.size(); ++index)
        painter.drawText(bars[index].adjusted(look.padLeft, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter, between);
}

/// A palette block: click to add it, or drag it onto the canvas.
class PaletteBlock final : public QPushButton
{
public:
    PaletteBlock(QWidget* parent, Look look, QString templateId)
        : QPushButton(parent), look_(std::move(look)), templateId_(std::move(templateId))
    {
        setMinimumHeight(look_.minHeight + (look_.notch ? 6 : 0));
        setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
        setCursor(Qt::OpenHandCursor);
    }

    [[nodiscard]] QSize sizeHint() const override
    {
        return layout() ? layout()->sizeHint().expandedTo(QSize(0, minimumHeight())) : QPushButton::sizeHint();
    }
    [[nodiscard]] QSize minimumSizeHint() const override { return sizeHint(); }
    [[nodiscard]] int heightForWidth(int width) const override
    {
        return layout() ? std::max(layout()->totalHeightForWidth(width), minimumHeight())
                        : QPushButton::heightForWidth(width);
    }

    /// Draws the block as a container with `mouths` open mouths, the word
    /// `between` on the bar between two of them. Its row then needs
    /// MouthsHeight(mouths) more room at the bottom.
    void SetMouths(int mouths, QString between)
    {
        mouths_ = mouths;
        between_ = std::move(between);
        setProperty("mouths", mouths_);
        setMinimumHeight(look_.minHeight + (look_.notch ? 6 : 0) + MouthsHeight(mouths_));
        update();
    }
    [[nodiscard]] int Mouths() const noexcept { return mouths_; }

protected:
    void paintEvent(QPaintEvent*) override
    {
        if (mouths_ > 0) PaintContainer(*this, look_, mouths_, between_);
        else PaintBlock(*this, look_, QColor());
    }
    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton) pressed_ = event->position().toPoint();
        QPushButton::mousePressEvent(event);
    }
    void mouseMoveEvent(QMouseEvent* event) override
    {
        if ((templateId_.isEmpty() && eventDrag_.isEmpty()) || !(event->buttons() & Qt::LeftButton) ||
            (event->position().toPoint() - pressed_).manhattanLength() < QApplication::startDragDistance())
            return QPushButton::mouseMoveEvent(event);
        setDown(false);
        if (!eventDrag_.isEmpty()) StartDrag(*this, kEventMime, eventDrag_, Qt::CopyAction, pressed_);
        else StartDrag(*this, kTemplateMime, templateId_, Qt::CopyAction, pressed_);
    }

public:
    /// An event's hat: dragged onto the canvas, the event starts where it is let go.
    void SetEventDrag(const std::string& typeName, const std::string& event)
    {
        eventDrag_ = QByteArray::fromStdString(typeName + "\n" + event);
    }

private:
    QByteArray eventDrag_;
    Look look_;
    QString templateId_;
    QPoint pressed_;
    int mouths_ = 0;
    QString between_;
};

/// A value block in the palette: drag it onto a value box to use it there.
class PaletteValue final : public QLabel
{
public:
    PaletteValue(QWidget* parent, const QString& text, QString code)
        : QLabel(text, parent), code_(std::move(code))
    {
        setTextFormat(Qt::PlainText);
        setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
        setCursor(Qt::OpenHandCursor);
    }

protected:
    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton) pressed_ = event->position().toPoint();
        QLabel::mousePressEvent(event);
    }
    void mouseMoveEvent(QMouseEvent* event) override
    {
        if (!(event->buttons() & Qt::LeftButton) ||
            (event->position().toPoint() - pressed_).manhattanLength() < QApplication::startDragDistance())
            return QLabel::mouseMoveEvent(event);
        StartDrag(*this, kValueMime, code_, Qt::CopyAction, pressed_);
    }

private:
    QString code_;
    QPoint pressed_;
};

/// Keeps a style sheet that has not changed: setting one, even the same
/// one, restyles every widget under it.
void KeepStyleSheet(QWidget* widget, const QString& sheet)
{
    if (widget && widget->styleSheet() != sheet) widget->setStyleSheet(sheet);
}

} // namespace

void BehaviorBlocksCanvas::ApplyChrome()
{
    const auto chrome = ChromeFor(theme_);
    const auto panel = chrome.panel.name();
    const auto text = chrome.text.name();
    const auto muted = chrome.muted.name();
    const auto border = chrome.border.name();
    KeepStyleSheet(this, QStringLiteral(
        "QWidget#SagaBehaviorBlocksCanvas, QWidget#SagaBlocksPalette, QWidget#SagaBlocksChips,"
        " QSplitter#SagaBlocksSplit, QWidget#SagaBlocksVariables { background: %1; color: %2; }"
        " QWidget#SagaBlocksFooter { background: %5; }"
        " QLabel { color: %2; background: transparent; }"
        " QLabel#SagaBlocksMuted, QLabel#SagaBlocksFooterTitle, QLabel#SagaBlocksFooterNote { color: %3; }"
        " QScrollArea { background: transparent; border: none; }"
        " QSplitter::handle { background: %4; height: 1px; }"
        " QComboBox { background: %1; color: %2; border: 1px solid %4; padding: 3px 8px; }"
        " QComboBox QAbstractItemView { background: %1; color: %2; selection-background-color: %6; }"
        " QPlainTextEdit#SagaBlocksCode { background: %5; color: %2; border: none; }"
        " QLineEdit#SagaBlocksVariableName, QLineEdit#SagaBlocksSearch { background: %1; color: %2;"
        " border: 1px solid %4; padding: 3px 6px; }"
        " QPushButton#SagaBlocksTextButton, QToolButton#SagaBlocksTextButton { background: transparent; color: %3;"
        " border: 1px dashed %4; padding: 4px 9px; }"
        " QPushButton#SagaBlocksTextButton:hover, QToolButton#SagaBlocksTextButton:hover { color: %2; border-color: %3; }"
        " QScrollBar:vertical { background: transparent; width: 10px; margin: 0px; }"
        " QScrollBar:horizontal { background: transparent; height: 10px; margin: 0px; }"
        " QScrollBar::handle { background: %4; border-radius: 4px; min-height: 24px; min-width: 24px; }"
        " QScrollBar::handle:hover { background: %3; }"
        " QScrollBar::add-line, QScrollBar::sub-line { width: 0px; height: 0px; }"
        " QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }")
        .arg(panel, text, muted, border, chrome.footer.name(), chrome.accent.name()));
    setAutoFillBackground(true);
    for (auto* rule : findChildren<QFrame*>(QStringLiteral("SagaBlocksRule")))
        KeepStyleSheet(rule, QStringLiteral("background: %1; border: none;").arg(border));
    static_cast<DotCanvas*>(events_)->SetColors(chrome.canvas, chrome.dots, chrome.accent);
    KeepStyleSheet(zoomBar_, QStringLiteral(
        "QWidget#SagaBlocksZoom { background: %1; border: 1px solid %2; border-radius: 4px; }"
        " QToolButton { color: %3; border: none; padding: 3px 9px; font-size: 13px; }"
        " QToolButton:hover { background: %2; border-radius: 3px; }")
        .arg(chrome.panel.name(), chrome.border.name(), chrome.text.name()));
    PlaceZoomBar();
    footerTitle_->setFont(SansFont(11, 600));
    footerTitle_->setText(FooterTitle(sourceName_));
    KeepStyleSheet(categoryList_, QStringLiteral("QWidget#SagaBlocksCategoryList { background: %1;"
        " border-right: 1px solid %2; }").arg(chrome.footer.name(), border));
    addPackage_->setFont(SansFont(12, 600));
    KeepStyleSheet(addPackage_, QStringLiteral("QToolButton { color: %1; border: 0; border-top: 1px solid %2;"
        " padding: 10px 14px; text-align: left; } QToolButton:hover { background: %3; }")
        .arg(text, border, chrome.footer.name()));
    footerNote_->setFont(SansFont(11, 400));
    highlighter_->SetDark(chrome.dark);
    KeepStyleSheet(status_, QStringLiteral("color: %1;").arg(muted));
}

void BehaviorBlocksCanvas::BuildChips()
{
    // A package's category gets a chip only once the package gives the palette blocks.
    bool physics = false;
    for (const auto& entry : projection_.palette)
        if (CategoryOf(entry.category) == kPhysics) { physics = true; break; }
    // Removing the last physics module also removes the only way to clear this filter.
    if (!physics && projection_.Succeeded() && paletteCategory_ == kCategoryIds[kPhysics])
        paletteCategory_.clear();
    // The same chips as before stay as they are.
    std::string key;
    Print(key, static_cast<long long>(theme_));
    Print(key, sideList_);
    Print(key, physics);
    Print(key, paletteCategory_);
    if (key == chipsKey_) return;
    chipsKey_ = std::move(key);
    ClearLayout(chipsLayout_);
    ClearLayout(categoryListLayout_);
    QWidget* const holder = sideList_ ? categoryList_ : chips_;
    QLayout* const target = sideList_ ? static_cast<QLayout*>(categoryListLayout_) : chipsLayout_;
    const auto chrome = ChromeFor(theme_);
    for (int category = 0; category < kCode; ++category)
    {
        if (category == kPhysics && !physics) continue;
        auto* chip = new QToolButton(holder);
        chip->setObjectName(QStringLiteral("saga.blocks.chip.%1").arg(QString::fromLatin1(kCategoryIds[category])));
        chip->setProperty("category", QString::fromLatin1(kCategoryIds[category]));
        chip->setText(QString::fromLatin1(kCategoryNames[category]));
        chip->setCheckable(true);
        chip->setChecked(paletteCategory_ == kCategoryIds[category]);
        chip->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        chip->setFont(SansFont(12, 500));
        chip->setToolTip(QStringLiteral("Show only %1 blocks in the palette").arg(QString::fromLatin1(kCategoryNames[category])));
        // In the side list the marker keeps a gap before the name.
        QPixmap marker(sideList_ ? 26 : 14, 14);
        marker.setDevicePixelRatio(2.0);
        marker.fill(Qt::transparent);
        {
            QPainter painter(&marker);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(Qt::NoPen);
            painter.setBrush(CategoryColor(theme_, category));
            if (theme_ == BlockTheme::SoftPuzzle) painter.drawEllipse(QRectF(0, 0, 7, 7));
            else painter.drawRect(QRectF(0, 0, 7, 7));
        }
        chip->setIcon(QIcon(marker));
        chip->setIconSize(QSize(sideList_ ? 13 : 7, 7));
        QString style;
        switch (theme_)
        {
        case BlockTheme::SwissLabel:
            style = QStringLiteral("QToolButton { background: #FFFFFF; color: #111111; border: 1px solid #DCDCD7;"
                " border-radius: 0px; padding: 4px 8px; } QToolButton:checked { border-color: #111111; background: #F4F4F1; }");
            break;
        case BlockTheme::SoftPuzzle:
            style = QStringLiteral("QToolButton { background: %1; color: %2; border: 1px solid %1; border-radius: 12px;"
                " padding: 4px 9px; } QToolButton:checked { border-color: %2; }")
                .arg(QString::fromLatin1(kSoftFill[category]), QString::fromLatin1(kSoftText[category]));
            break;
        case BlockTheme::CodeLine:
            style = QStringLiteral("QToolButton { background: #22252A; color: #C8CCD3; border: 1px solid #30343B;"
                " border-radius: 3px; padding: 4px 8px; } QToolButton:checked { border-color: #C8CCD3; }");
            break;
        }
        if (sideList_)
        {
            // A plain list row: the open category is marked by a line on its left.
            style = QStringLiteral("QToolButton { background: transparent; color: %1; border: 0;"
                " border-left: 2px solid transparent; padding: 7px 10px; text-align: left; }"
                " QToolButton:hover { color: %2; }"
                " QToolButton:checked { background: %3; color: %2; border-left-color: %4; font-weight: 600; }")
                .arg(chrome.muted.name(), chrome.text.name(), chrome.panel.name(), chrome.accent.name());
            chip->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            chip->setToolTip(QStringLiteral("Show the %1 blocks").arg(QString::fromLatin1(kCategoryNames[category])));
        }
        chip->setStyleSheet(style);
        QObject::connect(chip, &QToolButton::clicked, this, [this, id = std::string(kCategoryIds[category])](bool checked)
        { SetPaletteCategory(checked || sideList_ ? id : std::string{}); });
        target->addWidget(chip);
    }
}

namespace
{
/// What a palette block does, then the C# it writes; low-level blocks say so.
/// @param faster Names the block's low-level version, which the High level leaves out.
QString PaletteToolTip(const BehaviorBlockTemplate& entry, bool faster)
{
    QStringList lines;
    if (!entry.description.empty()) lines << QString::fromStdString(entry.description);
    if (entry.level == "Low") lines << QStringLiteral("Low-level block: the exact engine call.");
    if (faster && !entry.faster.empty())
        lines << QStringLiteral("This has a low-level version for many objects at once: %1")
                     .arg(QString::fromStdString(entry.faster));
    if (!entry.ownerType.empty())
        lines << QStringLiteral("Runs a function of %1.").arg(QString::fromStdString(entry.ownerType));
    lines << QString::fromStdString(entry.code);
    return lines.join(QLatin1Char('\n'));
}

} // namespace

void BehaviorBlocksCanvas::BuildPalette()
{
    // The palette is built again only when what it lists or how it looks
    // changed, not each time the blocks on the canvas do.
    std::string key = libraryPrint_;
    Print(key, static_cast<long long>(theme_));
    Print(key, static_cast<long long>(depth_));
    Print(key, sideList_);
    Print(key, moreControlOpen_);
    Print(key, paletteCategory_);
    Print(key, paletteFilter_.toStdString());
    Print(key, projection_.diagnostic);
    for (const auto& type : projection_.behaviors)
    {
        Print(key, type.type);
        for (const auto& missing : type.missingEvents) Print(key, missing);
    }
    if (key == paletteKey_) return;
    paletteKey_ = std::move(key);
    ClearLayout(paletteLayout_);
    const auto chrome = ChromeFor(theme_);
    const auto heading = [&](int category)
    {
        // The side list already names the category.
        if (sideList_) return;
        auto* label = new QLabel(QString::fromLatin1(kCategoryNames[category]).toUpper(), palette_);
        label->setFont(SansFont(11, 600));
        label->setStyleSheet(QStringLiteral("color: %1; margin-top: 8px;").arg(CategoryColor(theme_, category).name()));
        paletteLayout_->addWidget(label);
    };
    // A search in the side list looks through every category.
    const auto shows = [&](int category)
    {
        return paletteCategory_.empty() || (sideList_ && !paletteFilter_.isEmpty()) ||
            paletteCategory_ == kCategoryIds[category];
    };
    // In the side list each block fills the row and ends with a +.
    const auto addPlus = [&](QPushButton* button, QHBoxLayout* row, const QColor& color)
    {
        if (!sideList_) return;
        // The words take the width and wrap there; the + stays at the end.
        QSizePolicy policy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        policy.setHeightForWidth(true);
        button->setSizePolicy(policy);
        auto* plus = new QLabel(QStringLiteral("+"), button);
        plus->setObjectName(QStringLiteral("SagaBlocksPaletteAdd"));
        plus->setFont(SansFont(16, 500));
        plus->setStyleSheet(QStringLiteral("color: %1; padding-left: 8px;").arg(color.name()));
        row->addWidget(plus);
    };
    const auto found = [&](const QString& text)
    { return paletteFilter_.isEmpty() || text.contains(paletteFilter_, Qt::CaseInsensitive); };
    const auto matchesOne = [&](const BehaviorBlockTemplate& entry)
    {
        QString words;
        for (const auto& token : entry.words) words += QString::fromStdString(token.text) + QLatin1Char(' ');
        return found(QString::fromStdString(entry.label)) || found(words) ||
            found(QString::fromStdString(entry.description)) || found(QString::fromStdString(entry.code));
    };
    // One block for one job: a family shows as its first block, found by
    // the words and C# of any of its blocks.
    const auto matches = [&](const BehaviorBlockTemplate& entry)
    {
        if (!entry.family.empty() && entry.family != entry.templateId) return false;
        if (matchesOne(entry)) return true;
        if (entry.family.empty()) return false;
        for (const auto& member : projection_.palette)
            if (member.family == entry.templateId && matchesOne(member)) return true;
        return false;
    };
    bool anyShown = false;

    if (shows(kEvents))
    {
        bool headed = false;
        for (const auto& type : projection_.behaviors)
            for (const auto& missing : type.missingEvents)
            {
                if (!found(EventLabel(missing))) continue;
                anyShown = true;
                if (!headed) heading(kEvents);
                headed = true;
                auto* entry = new PaletteBlock(palette_, LookFor(theme_, kEvents, Part::Hat), {});
                entry->setObjectName(QString::fromStdString("saga.blocks.palette.event." + type.type + "." + missing));
                entry->setToolTip(QStringLiteral("Add %1 to %2, or drag it onto the canvas")
                                      .arg(EventLabel(missing), QString::fromStdString(type.type)));
                entry->SetEventDrag(type.type, missing);
                auto* row = new QHBoxLayout(entry);
                const auto look = LookFor(theme_, kEvents, Part::Hat);
                row->setContentsMargins(look.padLeft, 0, look.padRight, look.notch ? 6 : 0);
                row->setSpacing(0);
                const auto* picture = BlockIcons::ForEvent(missing);
                AddMarker(row, entry, look, kEvents, picture, ShowsCode());
                auto [box, words] = WordsBox(entry);
                AddIcon(words, box, picture, PictureColor(look, picture, ShowsCode()));
                // Low depth names the C# method the event adds, as its stacks do.
                AddTokens(words, box, {{ShowsCode() ? "fn" : "w", ShowsCode() ? missing : EventLabel(missing).toStdString(), -1}},
                    {}, {}, kEvents, true, false);
                row->addWidget(box, 1);
                addPlus(entry, row, look.text);
                QObject::connect(entry, &QPushButton::clicked, this, [this, name = type.type, missing]
                { (void)Apply({.kind = "addEvent", .typeName = name, .event = missing}); });
                if (sideList_) paletteLayout_->addWidget(entry);
                else paletteLayout_->addWidget(entry, 0, Qt::AlignLeft);
            }
        if (!headed && !paletteCategory_.empty() && paletteFilter_.isEmpty())
        {
            auto* none = new QLabel(QStringLiteral("Every event is already on the canvas."), palette_);
            none->setObjectName(QStringLiteral("SagaBlocksMuted"));
            none->setWordWrap(true);
            paletteLayout_->addWidget(none);
        }
    }

    // Blocks that show the exact engine call. In High depth they wait in a
    // closed "More control" section under the everyday blocks.
    const auto isLow = [](const BehaviorBlockTemplate& entry)
    { return entry.level == "Low" || entry.level == "low"; };
    std::vector<const BehaviorBlockTemplate*> everyday;
    std::vector<const BehaviorBlockTemplate*> moreControl;
    for (const auto& entry : projection_.palette)
    {
        if (!shows(CategoryOf(entry.category)) || !matches(entry)) continue;
        anyShown = true;
        if (depth_ == BlockDepth::High && isLow(entry)) moreControl.push_back(&entry);
        else everyday.push_back(&entry);
    }
    if (depth_ == BlockDepth::Low)
        std::stable_sort(everyday.begin(), everyday.end(),
            [&isLow](const BehaviorBlockTemplate* a, const BehaviorBlockTemplate* b)
            {
                const int ca = CategoryOf(a->category);
                const int cb = CategoryOf(b->category);
                if (ca != cb) return false;
                return isLow(*a) && !isLow(*b);
            });

    int category = -1;
    QWidget* moreControlBody = nullptr;
    QVBoxLayout* target = paletteLayout_;
    const auto addEntry = [&](const BehaviorBlockTemplate& entry)
    {
        const int entryCategory = CategoryOf(entry.category);
        if (entryCategory != category && target == paletteLayout_) heading(entryCategory);
        category = entryCategory;
        const auto look = LookFor(theme_, entryCategory, entry.container ? Part::Container : Part::Block);
        auto* button = new PaletteBlock(palette_, look, QString::fromStdString(entry.templateId));
        button->setObjectName(QString::fromStdString("saga.blocks.palette." + entry.templateId));
        button->setToolTip(PaletteToolTip(entry, depth_ != BlockDepth::High));
        // A container shows its mouths, so an if reads as a block that holds
        // blocks, and an if with an otherwise shows both places.
        const int mouths = entry.container ? std::max(1, entry.bodies) : 0;
        if (mouths > 0) button->SetMouths(mouths, ShowsCode() ? QStringLiteral("else") : QStringLiteral("Otherwise"));
        auto* row = new QHBoxLayout(button);
        row->setContentsMargins(look.padLeft, 0, look.padRight, (look.notch ? 6 : 0) + MouthsHeight(mouths));
        row->setSpacing(0);
        const auto* picture = BlockIcons::ForBlock(entry.templateId, BlockIcons::FirstChoice(entry.words));
        AddMarker(row, button, look, entryCategory, picture, ShowsCode());
        auto [box, words] = WordsBox(button);
        AddIcon(words, box, picture, PictureColor(look, picture, ShowsCode()));
        auto tokens = ShowsCode() ? entry.tokens : entry.words;
        // A box that starts with a known value, such as Time.Elapsed, reads
        // as that value block (the game time), as it will once placed.
        auto inputs = entry.inputs;
        for (auto& input : inputs)
            for (const auto& value : projection_.values)
                if (input.valueWords.empty() && !value.code.empty() && value.code == input.value)
                {
                    input.valueBlock = value.templateId;
                    input.valueCondition = value.condition;
                    input.valueWords = value.words;
                }
        AddTokens(words, box, tokens, entry.templateId, inputs, entryCategory, false, false);
        row->addWidget(box, 1);
        addPlus(button, row, look.text);
        QObject::connect(button, &QPushButton::clicked, this, [this, id = entry.templateId] { (void)AddFromPalette(id); });
        if (sideList_) target->addWidget(button);
        else target->addWidget(button, 0, Qt::AlignLeft);
    };
    for (const BehaviorBlockTemplate* entry : everyday)
        addEntry(*entry);

    // Value blocks wait under the blocks: dragged onto a value box, one fills it.
    bool valuesHeaded = false;
    for (const auto& value : projection_.values)
    {
        const int valueCategory = CategoryOf(value.category);
        QStringList words;
        for (const auto& [kind, text] : value.words)
            words << (kind == "value" ? QStringLiteral("[%1]").arg(QString::fromStdString(text))
                                      : QString::fromStdString(text));
        const auto text = words.join(QLatin1Char(' '));
        if (!shows(valueCategory) || !(found(text) || found(QString::fromStdString(value.label)) ||
                                         found(QString::fromStdString(value.code))))
            continue;
        anyShown = true;
        if (!valuesHeaded)
        {
            auto* label = new QLabel(QStringLiteral("Values: drag one onto a box"), palette_);
            label->setObjectName(QStringLiteral("SagaBlocksMuted"));
            label->setFont(SansFont(11, 600));
            label->setStyleSheet(QStringLiteral("color: %1; margin-top: 8px;").arg(chrome.muted.name()));
            paletteLayout_->addWidget(label);
            valuesHeaded = true;
        }
        const auto color = CategoryColor(theme_, valueCategory);
        auto* pill = new PaletteValue(palette_,
            ShowsCode() ? QString::fromStdString(value.code) : text, QString::fromStdString(value.code));
        pill->setObjectName(QString::fromStdString("saga.blocks.palette.value." + value.templateId));
        pill->setFont(ShowsCode() ? MonoFont(12) : SansFont(12, value.condition ? 700 : 500));
        pill->setStyleSheet(QStringLiteral(
            "QLabel { color: %1; background: transparent; border: 1px solid %1; border-radius: %2px; padding: 2px 8px; }")
                                .arg(color.name(), value.condition ? QStringLiteral("2") : QStringLiteral("9")));
        pill->setToolTip(QStringLiteral("In C#: %1\nDrag onto a value box").arg(QString::fromStdString(value.code)));
        paletteLayout_->addWidget(pill, 0, Qt::AlignLeft);
    }
    if (!anyShown && !paletteFilter_.isEmpty())
    {
        auto* none = new QLabel(QStringLiteral("No block matches \u201C%1\u201D.").arg(paletteFilter_), palette_);
        none->setObjectName(QStringLiteral("SagaBlocksMuted"));
        none->setWordWrap(true);
        paletteLayout_->addWidget(none);
    }

    if (!moreControl.empty())
    {
        auto* toggle = new QToolButton(palette_);
        toggle->setObjectName(QStringLiteral("SagaBlocksMoreControl"));
        toggle->setCheckable(true);
        const bool open = moreControlOpen_ || !paletteFilter_.isEmpty();
        toggle->setChecked(open);
        toggle->setAutoRaise(true);
        toggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        toggle->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
        toggle->setText(QStringLiteral("More control (%1)").arg(moreControl.size()));
        toggle->setToolTip(QStringLiteral(
            "Blocks that show the exact engine call. They do the same work as the "
            "blocks above, with every setting in view."));
        toggle->setStyleSheet(QStringLiteral("margin-top: 12px; color: %1;")
                                  .arg(chrome.muted.name()));
        paletteLayout_->addWidget(toggle, 0, Qt::AlignLeft);
        moreControlBody = new QWidget(palette_);
        moreControlBody->setObjectName(QStringLiteral("SagaBlocksMoreControlBlocks"));
        auto* moreLayout = new QVBoxLayout(moreControlBody);
        moreLayout->setContentsMargins(0, 0, 0, 0);
        moreLayout->setSpacing(paletteLayout_->spacing());
        moreControlBody->setVisible(open);
        paletteLayout_->addWidget(moreControlBody);
        target = moreLayout;
        category = -1;
        for (const BehaviorBlockTemplate* entry : moreControl)
            addEntry(*entry);
        QObject::connect(toggle, &QToolButton::toggled, this,
            [this, toggle, moreControlBody](bool open)
            {
                moreControlOpen_ = open;
                toggle->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
                moreControlBody->setVisible(open);
            });
    }
}

} // namespace SagaEditor
