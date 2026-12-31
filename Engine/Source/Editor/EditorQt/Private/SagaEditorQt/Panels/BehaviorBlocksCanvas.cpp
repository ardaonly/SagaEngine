// SPDX-License-Identifier: MPL-2.0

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

namespace SagaEditor
{
namespace
{
constexpr const char* kTemplateMime = "application/x-saga-block-template";
constexpr const char* kBlockMime = "application/x-saga-block-id";
/// A value block dragged from the palette carries the C# it writes.
constexpr const char* kValueMime = "application/x-saga-value-block";
/// An event's hat dragged from the palette: "Door\nOnStart".
constexpr const char* kEventMime = "application/x-saga-block-event";
/// Where on the dragged block the pointer took hold of it, "x,y", so it
/// lands where its picture is let go.
constexpr const char* kHoldMime = "application/x-saga-block-hold";
/// The size of the dragged block's picture, "width,height".
constexpr const char* kPictureMime = "application/x-saga-block-picture";

/// How large the blocks on the canvas are drawn, 1 being their own size.
/// The canvas sets it while it builds its stacks; the palette and the
/// panels around the blocks keep their own size.
double gBlockZoom = 1.0;
constexpr double kZoomStep = 0.1;
constexpr double kZoomSmallest = 0.5;
constexpr double kZoomLargest = 1.5;

/// A length on the canvas at the current zoom. Zero stays zero.
int Z(int length)
{
    if (length == 0 || gBlockZoom == 1.0) return length;
    return std::max(1, static_cast<int>(std::lround(length * gBlockZoom)));
}

/// Sets the zoom for what is built while it lives.
class ZoomScope
{
public:
    explicit ZoomScope(double zoom) : saved_(gBlockZoom) { gBlockZoom = zoom; }
    ~ZoomScope() { gBlockZoom = saved_; }
    ZoomScope(const ZoomScope&) = delete;
    ZoomScope& operator=(const ZoomScope&) = delete;

private:
    double saved_;
};

// The categories and their colors in each look. The names shown are the
// plain ones (Sensing, Operators); the ids stay. "Detect" asks about the
// world (distance, keys, the clock), "Math" works a value out and "Lists"
// keeps many values in order. "Code" is C# that has no block of its own,
// such as a call to one of the behavior's functions. "Physics" belongs to
// the com.saga.physics package and shows only when the package gives the
// palette blocks.
enum Category : int
{
    kEvents, kControl, kMotion, kLooks, kDetect, kMath, kGame, kVariables, kLists, kPhysics, kCode, kCategoryCount
};
constexpr const char* kCategoryIds[kCategoryCount] = {
    "Events", "Control", "Motion", "Looks", "Detect", "Math", "Game", "Variables", "Lists", "Physics", "Code"};
constexpr const char* kCategoryNames[kCategoryCount] = {
    "Events", "Control", "Motion", "Looks", "Sensing", "Operators", "Game", "Variables", "Lists", "Physics", "C#"};
constexpr const char* kSwissColor[kCategoryCount] = {
    "#D9930D", "#9333C4", "#1F63D6", "#C23A4B", "#0B7FA6", "#4F46C8", "#3E8A2E", "#B45B0A", "#8A5A2B", "#0E8C8C",
    "#77776F"};
constexpr const char* kSoftFill[kCategoryCount] = {
    "#FCEBC7", "#EEDDFA", "#DCE7FD", "#FADADF", "#D4EEF7", "#E2E0FA", "#DDF0D6", "#FBE2CC", "#F1E4D6", "#D3F1EF",
    "#ECECE8"};
constexpr const char* kSoftText[kCategoryCount] = {
    "#6B4700", "#5B1E85", "#123F8F", "#7E1F2C", "#0A4F69", "#2E2878", "#23561A", "#6E3405", "#55361A", "#0B5454",
    "#3D3D3A"};
constexpr const char* kCodeColor[kCategoryCount] = {
    "#E2BE7A", "#C58AE5", "#67AEF5", "#E07F88", "#56B7DB", "#9A94F0", "#9BC57E", "#D9A066", "#C9A27A", "#5FC7C2",
    "#8A91A0"};
constexpr const char* kGlyphs[kCategoryCount] = {
    "M13 2L4 14H11L10 22L20 9H13Z",
    "M6 3V21M6 8H12A6 6 0 0 1 18 14V21",
    "M5 12H19M13 6L19 12L13 18",
    "M4 9H8L13 5V19L8 15H4ZM16.5 9A4 4 0 0 1 16.5 15",
    "M2 12C5 7 8.5 5 12 5C15.5 5 19 7 22 12C19 17 15.5 19 12 19C8.5 19 5 17 2 12ZM12 9A3 3 0 1 0 12 15A3 3 0 1 0 12 9",
    "M4 7H10M7 4V10M14 7H20M4 17H10M14 15H20M14 19H20",
    "M12 3L14.6 9.2L21 9.6L16 13.8L17.6 20L12 16.6L6.4 20L8 13.8L3 9.6L9.4 9.2Z",
    "M8 4C5 4 5 8 5 10S3 12 3 12S5 12 5 14S5 20 8 20M16 4C19 4 19 8 19 10S21 12 21 12S19 12 19 14S19 20 16 20",
    "M3 5H5V7H3ZM3 11H5V13H3ZM3 17H5V19H3ZM8 6H21M8 12H21M8 18H21",
    "M4 18C6 9 10 5 13 5M16 7A3 3 0 1 0 16 13A3 3 0 1 0 16 7M3 21H21",
    "M8 7L3 12L8 17M16 7L21 12L16 17"};
// Small line pictures on the blocks, drawn on a 24 by 24 grid like the
// category glyphs: a flag for the game starting, an arrow for a turn, the
// way a block moves. Only the sentences show them; C# reads without.
namespace BlockIcons
{
constexpr const char* kFlag = "M5 21V4M5 4H17L14.5 8L17 12H5";
constexpr const char* kForever = "M6 8C2 8 2 16 6 16C10 16 14 8 18 8C22 8 22 16 18 16C14 16 10 8 6 8Z";
constexpr const char* kAppear = "M12 3V7M12 17V21M3 12H7M17 12H21M6 6L8.5 8.5M15.5 15.5L18 18M6 18L8.5 15.5M15.5 8.5L18 6";
constexpr const char* kRemoved = "M12 3A9 9 0 1 0 12 21A9 9 0 1 0 12 3M9 9L15 15M15 9L9 15";
constexpr const char* kTouch = "M8 7A5 5 0 1 0 8 17A5 5 0 1 0 8 7M16 7A5 5 0 1 0 16 17A5 5 0 1 0 16 7";
constexpr const char* kApart = "M6 8A4 4 0 1 0 6 16A4 4 0 1 0 6 8M18 8A4 4 0 1 0 18 16A4 4 0 1 0 18 8";
constexpr const char* kPlayer = "M12 4A3.5 3.5 0 1 0 12 11A3.5 3.5 0 1 0 12 4M5 20C5 16 8 14 12 14C16 14 19 16 19 20";
constexpr const char* kTurn = "M20 12A8 8 0 1 1 17.7 6.3M20 4V9H15";
constexpr const char* kForward = "M12 20V4M6 10L12 4L18 10";
constexpr const char* kBack = "M12 4V20M6 14L12 20L18 14";
constexpr const char* kRight = "M4 12H20M14 6L20 12L14 18";
constexpr const char* kLeft = "M20 12H4M10 6L4 12L10 18";
constexpr const char* kUp = "M12 17V3M7 8L12 3L17 8M5 21H19";
constexpr const char* kDown = "M12 3V17M7 12L12 17L17 12M5 21H19";
constexpr const char* kTarget = "M12 3A9 9 0 1 0 12 21A9 9 0 1 0 12 3M12 8A4 4 0 1 0 12 16A4 4 0 1 0 12 8";
constexpr const char* kChase = "M3 12H14M9 7L14 12L9 17M19 10A2 2 0 1 0 19 14A2 2 0 1 0 19 10";
constexpr const char* kEye = "M2 12C5 7 8.5 5 12 5C15.5 5 19 7 22 12C19 17 15.5 19 12 19C8.5 19 5 17 2 12ZM12 9A3 3 0 1 0 12 15A3 3 0 1 0 12 9";
constexpr const char* kWalk = "M7 4C5 4 4 6 4 8S5 12 7 12S9 10 9 8S8 4 7 4M17 10C15 10 14 12 14 14S15 18 17 18S19 16 19 14S18 10 17 10";
constexpr const char* kClock = "M12 3A9 9 0 1 0 12 21A9 9 0 1 0 12 3M12 7V12L15.5 14";
constexpr const char* kRepeat = "M17 2L21 6L17 10M3 11V9A3 3 0 0 1 6 6H21M7 22L3 18L7 14M21 13V15A3 3 0 0 1 18 18H3";
constexpr const char* kKey = "M3 6H21V18H3ZM7 14H17M7 10H7.01M11 10H11.01M15 10H15.01";
constexpr const char* kMessage = "M3 6H21V18H3ZM3 6L12 13L21 6";
constexpr const char* kColor = "M12 3C9 8 6 11 6 14.5A6 6 0 0 0 18 14.5C18 11 15 8 12 3Z";
constexpr const char* kSay = "M4 5H20V15H10L6 19V15H4Z";
constexpr const char* kSpeaker = "M4 9H8L13 5V19L8 15H4ZM16.5 8.5A5 5 0 0 1 16.5 15.5M19 6A8.5 8.5 0 0 1 19 18";
constexpr const char* kSize = "M4 20L20 4M14 4H20V10M10 20H4V14";
constexpr const char* kTrash = "M4 7H20M9 7V4H15V7M6 7L7 20H17L18 7";
constexpr const char* kCopy = "M8 8H20V20H8ZM4 16V4H16";
constexpr const char* kNew = "M4 4H20V20H4ZM12 8V16M8 12H16";
constexpr const char* kDice = "M4 4H20V20H4ZM8.5 8.5H8.51M15.5 15.5H15.51M12 12H12.01M15.5 8.5H15.51M8.5 15.5H8.51";
constexpr const char* kStop = "M6 6H18V18H6Z";
constexpr const char* kScene = "M6 21V3H18V21M14 12H14.01M3 21H21";
constexpr const char* kLight = "M9 18H15M10 21H14M12 3A6 6 0 0 0 8 13.5V16H16V13.5A6 6 0 0 0 12 3";
constexpr const char* kNumber = "M9 4L7 20M17 4L15 20M4 9H20M3 15H19";
constexpr const char* kReplay = "M4 5H20V19H4ZM4 9H20M4 15H20M8 5V9M16 5V9M8 15V19M16 15V19";
constexpr const char* kForce = "M3 12H16M11 7L16 12L11 17M20 5V19";
constexpr const char* kClick = "M6 3L18 12L12.5 13L15.5 19.5L13 20.5L10 14L6 18Z";
constexpr const char* kList = "M3 5H5V7H3ZM3 11H5V13H3ZM3 17H5V19H3ZM8 6H21M8 12H21M8 18H21";

/// The picture for an event's hat, such as the flag for OnStart.
const char* ForEvent(std::string_view event)
{
    if (event == "OnStart") return kFlag;
    if (event == "OnUpdate") return kForever;
    if (event == "OnCreate") return kAppear;
    if (event == "OnDestroy") return kRemoved;
    if (event == "OnTouch") return kTouch;
    if (event == "OnTouchEnd") return kApart;
    if (event == "OnClick") return kClick;
    if (event == "OnPlayerJoined" || event == "OnPlayerLeft") return kPlayer;
    return nullptr;
}

/// The picture for a block, by its block and the way it moves (its first
/// picked word, such as "left" in "move left 2 meters"); null for none.
const char* ForBlock(std::string_view id, std::string_view way)
{
    const auto starts = [id](std::string_view prefix) { return id.substr(0, prefix.size()) == prefix; };
    const auto is = [id](std::initializer_list<std::string_view> ids)
    { return std::find(ids.begin(), ids.end(), id) != ids.end(); };
    if (starts("motion.step") || starts("motion.rise") || starts("motion.lower") || starts("motion.shift"))
    {
        if (way == "back") return kBack;
        if (way == "up") return kUp;
        if (way == "down") return kDown;
        if (way == "right") return kRight;
        if (way == "left") return kLeft;
        return kForward;
    }
    if (is({"motion.glide", "motion.move"})) return kForward;
    if (is({"motion.spin", "motion.rotate", "motion.face-direction", "motion.rotation"})) return kTurn;
    if (is({"motion.position", "motion.go-to-object", "motion.slide-to", "game.object-position", "motion.set-x",
            "motion.set-y", "motion.set-z"})) return kTarget;
    if (is({"motion.chase"})) return kChase;
    if (is({"motion.face"})) return kEye;
    if (is({"motion.walk", "motion.walk-input"})) return kWalk;
    if (is({"control.every", "control.after"})) return kClock;
    if (is({"control.repeat", "control.while", "control.for-each"})) return kRepeat;
    if (is({"control.if-pressed", "control.if-held", "control.if-released", "detect.if-pushed",
            "detect.input-value"})) return kKey;
    if (is({"control.received", "game.broadcast"})) return kMessage;
    if (is({"control.if-touching", "control.if-touched"})) return kTouch;
    if (is({"control.if-near", "detect.distance"})) return kTarget;
    if (is({"control.stop"})) return kStop;
    if (is({"looks.visible", "looks.toggle", "game.object-shown", "detect.if-shown"})) return kEye;
    if (is({"looks.color", "looks.hex", "looks.blend", "looks.opacity", "game.object-color"})) return kColor;
    if (is({"game.say"}) || starts("api:M:SagaEngine.Scripting.SagaScript.Say(")) return kSay;
    if (starts("api:M:SagaEngine.Scripting.SagaScript.PlaySound(")) return kSpeaker;
    if (is({"looks.play-animation", "looks.stop-animation", "control.if-animation", "control.animation-event"}))
        return kReplay;
    if (is({"motion.scale", "looks.grow", "looks.size-percent", "looks.multiply-size"})) return kSize;
    if (is({"game.destroy", "game.destroy-touched", "game.object-remove"})) return kTrash;
    if (is({"game.copy", "game.copy-at"})) return kCopy;
    if (is({"game.spawn"})) return kNew;
    if (is({"math.random", "math.if-chance"})) return kDice;
    if (is({"game.load-scene", "game.load-scene-at", "game.arrive", "game.restart-scene"})) return kScene;
    if (starts("looks.light-")) return kLight;
    if (starts("variable.shared-") || is({"control.if-shared"})) return kNumber;
    if (starts("replay.")) return kReplay;
    if (starts("list.")) return kList;
    if (is({"detect.game-time"})) return kClock;
    return nullptr;
}

/// The first word a block shows to pick, or empty.
std::string_view FirstChoice(const std::vector<BehaviorBlockToken>& words)
{
    for (const auto& token : words)
        if (token.kind == "choice") return token.text;
    return {};
}
} // namespace BlockIcons

constexpr const char* kColorNames[] = {
    "White", "Black", "Gray", "Red", "Orange", "Yellow", "Gold", "Green", "Blue", "Purple", "Pink", "Clear"};

QColor Hex(const char* value) { return QColor(QString::fromLatin1(value)); }

/// Lays its widgets out in a row and starts a new row when the next one no
/// longer fits, so every category chip stays visible in a narrow Code Box.
class WrapLayout final : public QLayout
{
public:
    explicit WrapLayout(QWidget* parent) : QLayout(parent) {}
    /// The gap between lines; by default the same as between items.
    void SetLineSpacing(int spacing) { lineSpacing_ = spacing; }
    /// Puts each item in the middle of its line, and the lines in the
    /// middle of the height they are given, as the words of a block sit.
    void SetCentered(bool centered) { centered_ = centered; }
    ~WrapLayout() override
    {
        while (auto* item = takeAt(0)) delete item;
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
    [[nodiscard]] bool hasHeightForWidth() const override { return true; }
    [[nodiscard]] int heightForWidth(int width) const override { return Arrange(QRect(0, 0, width, 0), false); }
    void setGeometry(const QRect& rect) override
    {
        QLayout::setGeometry(rect);
        (void)Arrange(rect, true);
    }
    [[nodiscard]] QSize sizeHint() const override { return minimumSize(); }
    [[nodiscard]] QSize minimumSize() const override
    {
        // As narrow as the widest chip: the rest wraps.
        QSize size;
        for (const auto* item : items_) size = size.expandedTo(item->minimumSize());
        const auto margins = contentsMargins();
        return size + QSize(margins.left() + margins.right(), margins.top() + margins.bottom());
    }

private:
    int Arrange(const QRect& rect, bool place) const
    {
        const auto margins = contentsMargins();
        const auto area = rect.adjusted(margins.left(), margins.top(), -margins.right(), -margins.bottom());
        const int between = lineSpacing_ >= 0 ? lineSpacing_ : spacing();
        // The lines first, so the items of one line can share its middle.
        std::vector<std::pair<std::size_t, int>> lines; // first item, height
        int x = area.x();
        for (std::size_t index = 0; index < items_.size(); ++index)
        {
            const auto hint = items_[index]->sizeHint();
            if (lines.empty() || (x > area.x() && x + hint.width() > area.right() + 1))
            {
                lines.emplace_back(index, 0);
                x = area.x();
            }
            lines.back().second = std::max(lines.back().second, hint.height());
            x += hint.width() + spacing();
        }
        int total = 0;
        for (const auto& line : lines) total += line.second;
        if (!lines.empty()) total += between * static_cast<int>(lines.size() - 1);
        if (place)
        {
            int y = area.y();
            if (centered_ && area.height() > total) y += (area.height() - total) / 2;
            for (std::size_t line = 0; line < lines.size(); ++line)
            {
                const auto end = line + 1 < lines.size() ? lines[line + 1].first : items_.size();
                const int height = lines[line].second;
                x = area.x();
                for (auto index = lines[line].first; index < end; ++index)
                {
                    const auto hint = items_[index]->sizeHint();
                    const int down = centered_ ? (height - hint.height()) / 2 : 0;
                    items_[index]->setGeometry(QRect(QPoint(x, y + down), hint));
                    x += hint.width() + spacing();
                }
                y += height + between;
            }
        }
        return total + margins.top() + margins.bottom();
    }

    std::vector<QLayoutItem*> items_;
    int lineSpacing_ = -1;
    bool centered_ = false;
};

/// Adds a part of a block's row: in the middle of a straight row, or as the
/// next item of a row that wraps.
void AddPart(QLayout* row, QWidget* part)
{
    if (auto* straight = qobject_cast<QBoxLayout*>(row)) straight->addWidget(part, 0, Qt::AlignVCenter);
    else row->addWidget(part);
}

/// A gap in a straight row; a row that wraps keeps its own gaps.
void AddGap(QLayout* row, int gap)
{
    if (auto* straight = qobject_cast<QBoxLayout*>(row)) straight->addSpacing(Z(gap));
}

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

int CategoryOf(const std::string& id)
{
    for (int index = 0; index < kCategoryCount; ++index)
        if (id == kCategoryIds[index]) return index;
    return kCode;
}

QFont SansFont(int pixels, int weight)
{
    QFont font;
    font.setFamilies({QStringLiteral("Inter"), QStringLiteral("Segoe UI"), QStringLiteral("Helvetica Neue"),
        QStringLiteral("Arial")});
    font.setPixelSize(Z(pixels));
    font.setWeight(static_cast<QFont::Weight>(weight));
    return font;
}

QFont MonoFont(int pixels, int weight = 400)
{
    QFont font;
    font.setFamilies({QStringLiteral("JetBrains Mono"), QStringLiteral("Cascadia Mono"), QStringLiteral("Consolas"),
        QStringLiteral("Menlo")});
    font.setStyleHint(QFont::Monospace);
    font.setPixelSize(Z(pixels));
    font.setWeight(static_cast<QFont::Weight>(weight));
    return font;
}

/// The colors of everything around the blocks in one look.
struct Chrome
{
    QColor panel, text, muted, border, canvas, dots, footer, accent, error;
    int gap = 6;
    QMargins inner;
    bool dark = false;
};

Chrome ChromeColors(BlockTheme theme);

/// The chrome of a look, its gaps at the current zoom.
Chrome ChromeFor(BlockTheme theme)
{
    auto chrome = ChromeColors(theme);
    chrome.gap = Z(chrome.gap);
    chrome.inner = QMargins(Z(chrome.inner.left()), Z(chrome.inner.top()), Z(chrome.inner.right()),
        Z(chrome.inner.bottom()));
    return chrome;
}

Chrome ChromeColors(BlockTheme theme)
{
    switch (theme)
    {
    case BlockTheme::CodeLine:
        return {Hex("#1B1C1F"), Hex("#E6E6E3"), Hex("#9A9C9F"), Hex("#2E3035"), Hex("#17181B"), Hex("#26282D"),
            Hex("#151619"), Hex("#67AEF5"), Hex("#E07F88"), 4, QMargins(6, 4, 0, 4), true};
    case BlockTheme::SoftPuzzle:
        // Each soft block keeps 6 pixels under it for its tab, which is the gap.
        return {Hex("#FFFFFF"), Hex("#111111"), Hex("#5C5C58"), Hex("#DCDCD7"), Hex("#FFFFFF"), Hex("#DDDDD8"),
            Hex("#FBFBF9"), Hex("#1F5EFF"), Hex("#C23A4B"), 0, QMargins(0, 4, 0, 4), false};
    case BlockTheme::SwissLabel:
        break;
    }
    return {Hex("#FFFFFF"), Hex("#111111"), Hex("#5C5C58"), Hex("#DCDCD7"), Hex("#FAFAF8"), QColor(),
        Hex("#FFFFFF"), Hex("#1F5EFF"), Hex("#C23A4B"), 6, QMargins(6, 6, 0, 6), false};
}

QColor CategoryColor(BlockTheme theme, int category)
{
    switch (theme)
    {
    case BlockTheme::CodeLine: return Hex(kCodeColor[category]);
    case BlockTheme::SoftPuzzle: return Hex(kSoftText[category]);
    case BlockTheme::SwissLabel: break;
    }
    return Hex(kSwissColor[category]);
}

using Radii = std::array<qreal, 4>; ///< Top left, top right, bottom right, bottom left.

/// How one block is drawn.
struct Look
{
    QColor fill, text, border, handle, marker;
    Radii radius{};
    int minHeight = 38;
    int padLeft = 10;
    int padRight = 12;
    int weight = 500;
    bool glyph = false;
    bool notch = false;
    bool hat = false;
    int category = kCode;
};

enum class Part { Block, Hat, Container, Middle };

Look LookFor(BlockTheme theme, int category, Part part)
{
    Look look;
    look.category = category;
    look.hat = part == Part::Hat;
    switch (theme)
    {
    case BlockTheme::SwissLabel:
        look.fill = Hex(look.hat ? "#111111" : "#FFFFFF");
        look.text = Hex(look.hat ? "#FFFFFF" : "#111111");
        look.border = Hex(look.hat ? "#111111" : "#CFCFCA");
        look.handle = Hex(look.hat ? "#6B6B66" : "#BDBDB8");
        look.marker = Hex(kSwissColor[category]);
        look.padRight = look.hat ? 14 : 12;
        break;
    case BlockTheme::SoftPuzzle:
        look.fill = Hex(kSoftFill[category]);
        look.text = Hex(kSoftText[category]);
        look.minHeight = 42;
        look.padLeft = 14;
        look.padRight = 14;
        look.weight = 600;
        look.notch = part != Part::Middle;
        look.radius = look.hat ? Radii{18, 18, 8, 8}
            : part == Part::Container ? Radii{8, 8, 8, 0}
            : part == Part::Middle ? Radii{0, 8, 8, 0} : Radii{8, 8, 8, 8};
        break;
    case BlockTheme::CodeLine:
        look.fill = Hex("#22252A");
        look.text = Hex("#C8CCD3");
        look.border = Hex("#30343B");
        look.handle = Hex("#4B4F57");
        look.marker = Hex(kCodeColor[category]);
        look.glyph = true;
        look.radius = {4, 4, 4, 4};
        look.minHeight = 34;
        look.weight = 400;
        break;
    }
    if (part == Part::Middle)
    {
        look.handle = QColor();
        look.marker = QColor();
        look.glyph = false;
        if (theme == BlockTheme::SwissLabel) look.minHeight = 30;
        if (theme == BlockTheme::CodeLine) look.minHeight = 28;
    }
    look.minHeight = Z(look.minHeight);
    look.padLeft = Z(look.padLeft);
    look.padRight = Z(look.padRight);
    for (auto& corner : look.radius) corner *= gBlockZoom;
    return look;
}

/// The arm of a C-shaped block, or its foot.
struct StripLook
{
    QColor fill, border;
    Radii radius{};
    bool leftOnly = false;
};

StripLook ArmFor(BlockTheme theme, int category)
{
    switch (theme)
    {
    case BlockTheme::SoftPuzzle: return {Hex(kSoftFill[category]), QColor(), {}, false};
    // The arm and foot share the block's fill, so a container reads as one C.
    case BlockTheme::CodeLine: return {Hex("#22252A"), Hex("#30343B"), {}, true};
    case BlockTheme::SwissLabel: break;
    }
    return {Hex("#FFFFFF"), Hex("#CFCFCA"), {}, true};
}

StripLook FootFor(BlockTheme theme, int category)
{
    switch (theme)
    {
    case BlockTheme::SoftPuzzle: return {Hex(kSoftFill[category]), QColor(), {0, 8, 8, 8}, false};
    case BlockTheme::CodeLine: return {Hex("#22252A"), Hex("#30343B"), {0, 0, 4, 4}, false};
    case BlockTheme::SwissLabel: break;
    }
    return {Hex("#FFFFFF"), Hex("#CFCFCA"), {}, false};
}

QPainterPath RoundedPath(const QRectF& rect, Radii radius)
{
    const qreal limit = std::min(rect.width(), rect.height()) / 2.0;
    for (auto& corner : radius) corner = std::min(corner, limit);
    const auto [tl, tr, br, bl] = radius;
    QPainterPath path;
    path.moveTo(rect.left() + tl, rect.top());
    path.lineTo(rect.right() - tr, rect.top());
    if (tr > 0) path.arcTo(QRectF(rect.right() - 2 * tr, rect.top(), 2 * tr, 2 * tr), 90, -90);
    path.lineTo(rect.right(), rect.bottom() - br);
    if (br > 0) path.arcTo(QRectF(rect.right() - 2 * br, rect.bottom() - 2 * br, 2 * br, 2 * br), 0, -90);
    path.lineTo(rect.left() + bl, rect.bottom());
    if (bl > 0) path.arcTo(QRectF(rect.left(), rect.bottom() - 2 * bl, 2 * bl, 2 * bl), 270, -90);
    path.lineTo(rect.left(), rect.top() + tl);
    if (tl > 0) path.arcTo(QRectF(rect.left(), rect.top(), 2 * tl, 2 * tl), 180, -90);
    path.closeSubpath();
    return path;
}

void PaintBlock(QWidget& widget, const Look& look, const QColor& accent)
{
    QPainter painter(&widget);
    painter.setRenderHint(QPainter::Antialiasing);
    const QRectF body(0, 0, widget.width(), widget.height() - (look.notch ? 6 : 0));
    const auto outline = look.border.isValid() ? body.adjusted(0.5, 0.5, -0.5, -0.5) : body;
    const auto path = RoundedPath(outline, look.radius);
    painter.fillPath(path, look.fill);
    if (look.notch) painter.fillPath(RoundedPath(QRectF(20, body.bottom() - 1, 20, 7), {0, 0, 5, 5}), look.fill);
    if (look.border.isValid())
    {
        painter.setPen(QPen(look.border, 1));
        painter.drawPath(path);
    }
    if (widget.property("sagaSelected").toBool())
    {
        painter.setPen(QPen(accent, 2));
        painter.drawPath(RoundedPath(body.adjusted(1, 1, -1, -1), look.radius));
    }
    if (widget.property("sagaDropHover").toBool()) painter.fillRect(QRectF(0, 0, body.width(), 3), accent);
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

bool AcceptsDrop(const QMimeData& mime, const QString& self)
{
    return mime.hasFormat(kTemplateMime) ||
        (mime.hasFormat(kBlockMime) && QString::fromUtf8(mime.data(kBlockMime)) != self);
}

std::shared_ptr<QMimeData> CopyMime(const QMimeData& source)
{
    auto copy = std::make_shared<QMimeData>();
    for (const auto& format : source.formats()) copy->setData(format, source.data(format));
    return copy;
}

using DropHandler = std::function<void(const QMimeData&)>;

/// Runs a drop after the drag is over: the drop can rebuild the canvas.
void DeferDrop(QWidget& widget, const DropHandler& drop, const QMimeData& mime)
{
    QTimer::singleShot(0, widget.window(), [drop, copy = CopyMime(mime)] { drop(*copy); });
}

QPoint ReadPoint(const QMimeData& mime, const char* format)
{
    const auto parts = mime.data(QString::fromLatin1(format)).split(',');
    return parts.size() == 2 ? QPoint(parts[0].toInt(), parts[1].toInt()) : QPoint();
}

/// How far a view scrolls this moment for a pointer in the band along its
/// edges: the nearer the edge, the faster. Nothing outside the view, so a
/// block taken to another panel does not scroll it.
QPoint EdgeStep(const QAbstractScrollArea& area, QPoint global)
{
    static constexpr int kBand = 32;
    const auto* view = area.viewport();
    const auto at = view->mapFromGlobal(global);
    if (!view->rect().contains(at)) return {};
    const auto speed = [](int into) { return 2 + std::clamp(into, 0, kBand) * 16 / kBand; };
    QPoint step;
    if (at.x() < kBand) step.rx() = -speed(kBand - at.x());
    else if (at.x() >= view->width() - kBand) step.rx() = speed(at.x() - (view->width() - kBand) + 1);
    if (at.y() < kBand) step.ry() = -speed(kBand - at.y());
    else if (at.y() >= view->height() - kBand) step.ry() = speed(at.y() - (view->height() - kBand) + 1);
    return step;
}

/// Scrolls the view by `step` as far as it goes, and returns how far it went.
QPoint ScrollBy(QAbstractScrollArea& area, QPoint step)
{
    QPoint went;
    for (auto [bar, by, out] : {std::tuple{area.horizontalScrollBar(), step.x(), &went.rx()},
             std::tuple{area.verticalScrollBar(), step.y(), &went.ry()}})
    {
        if (by == 0) continue;
        const int before = bar->value();
        bar->setValue(before + by);
        *out = bar->value() - before;
    }
    return went;
}

/// The view of the canvas's stacks, for a drag that starts anywhere on it.
QAbstractScrollArea* StacksView(QWidget& source)
{
    for (QWidget* widget = &source; widget; widget = widget->parentWidget())
        if (widget->objectName() == QStringLiteral("SagaBehaviorBlocksCanvas"))
            return widget->findChild<QAbstractScrollArea*>(QStringLiteral("SagaBlocksEventsScroll"));
    return nullptr;
}

/// Drags a block's picture. The picture stays under the pointer where the
/// block was taken hold of, and the view scrolls when the pointer nears its edges.
void StartDrag(QWidget& source, const char* mimeType, const QByteArray& data, Qt::DropAction action, QPoint hold = {})
{
    auto* drag = new QDrag(&source);
    auto* mime = new QMimeData;
    mime->setData(QString::fromLatin1(mimeType), data);
    const auto picture = source.grab();
    if (!QRect(QPoint(), source.size()).contains(hold)) hold = QPoint();
    mime->setData(QString::fromLatin1(kHoldMime), QByteArray::number(hold.x()) + ',' + QByteArray::number(hold.y()));
    mime->setData(QString::fromLatin1(kPictureMime),
        QByteArray::number(source.width()) + ',' + QByteArray::number(source.height()));
    drag->setMimeData(mime);
    drag->setPixmap(picture);
    drag->setHotSpot(hold);
    QPointer<QAbstractScrollArea> view = StacksView(source);
    QTimer edges;
    edges.setInterval(16);
    QObject::connect(&edges, &QTimer::timeout, [view]
    { if (view) (void)ScrollBy(*view, EdgeStep(*view, QCursor::pos())); });
    if (view) edges.start();
    drag->exec(action);
}

void StartDrag(QWidget& source, const char* mimeType, const QString& id, Qt::DropAction action, QPoint hold = {})
{
    StartDrag(source, mimeType, id.toUtf8(), action, hold);
}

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

/// The arm or foot of a C-shaped block.
class StripWidget final : public QWidget
{
public:
    StripWidget(QWidget* parent, StripLook look) : QWidget(parent), look_(std::move(look)) {}

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QRectF area(0, 0, width(), height());
        if (look_.leftOnly)
        {
            painter.fillRect(area, look_.fill);
            if (look_.border.isValid()) painter.fillRect(QRectF(0, 0, 1, height()), look_.border);
            return;
        }
        const auto path = RoundedPath(look_.border.isValid() ? area.adjusted(0.5, 0.5, -0.5, -0.5) : area, look_.radius);
        painter.fillPath(path, look_.fill);
        if (look_.border.isValid())
        {
            painter.setPen(QPen(look_.border, 1));
            painter.drawPath(path);
        }
    }

private:
    StripLook look_;
};

/// A block on the canvas: drawn in its look, dragged to move it, and a
/// place to drop a block before it (or inside it, for a container).
/// The words over the C# that the blocks write.
/// The method picker over the blocks, drawn as the design's "OnUpdate"
/// with a small arrow after it rather than as a boxed field.
class MethodPicker final : public QComboBox
{
public:
    using QComboBox::QComboBox;

    QSize sizeHint() const override
    {
        auto font = this->font();
        font.setWeight(QFont::DemiBold);
        const QFontMetrics metrics(font);
        int widest = 0;
        for (int index = 0; index < count(); ++index)
            widest = std::max(widest, metrics.horizontalAdvance(itemText(index)));
        return {widest + 30, metrics.height() + 10};
    }
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        if (underMouse() || hasFocus())
            painter.fillRect(rect(), palette().color(QPalette::Window));
        auto font = this->font();
        font.setWeight(QFont::DemiBold);
        painter.setFont(font);
        painter.setPen(palette().color(QPalette::Text));
        const QRect text = rect().adjusted(6, 0, -18, 0);
        painter.drawText(text, Qt::AlignLeft | Qt::AlignVCenter, currentText());
        const QPointF at(rect().right() - 10.0, rect().center().y() + 0.5);
        painter.setPen(Qt::NoPen);
        painter.setBrush(palette().color(QPalette::Text));
        painter.drawPolygon(QPolygonF{at + QPointF(-4, -2), at + QPointF(4, -2), at + QPointF(0, 3)});
    }
};

/// The C# beside the blocks, with its line numbers in a narrow column on
/// the left, as a code editor shows them.
class NumberedCode final : public QPlainTextEdit
{
public:
    explicit NumberedCode(QWidget* parent) : QPlainTextEdit(parent), gutter_(new Gutter(this))
    {
        gutter_->setObjectName(QStringLiteral("SagaBlocksCodeLineNumbers"));
        QObject::connect(this, &QPlainTextEdit::blockCountChanged, this, [this](int) { Fit(); });
        QObject::connect(this, &QPlainTextEdit::updateRequest, this, [this](const QRect& rect, int dy)
        {
            if (dy) gutter_->scroll(0, dy);
            else gutter_->update(0, rect.y(), gutter_->width(), rect.height());
            if (rect.contains(viewport()->rect())) Fit();
        });
        Fit();
    }

    [[nodiscard]] int GutterWidth() const
    {
        int digits = 2;
        for (int count = std::max(1, blockCount()); count >= 100; count /= 10) ++digits;
        return 14 + fontMetrics().horizontalAdvance(QLatin1Char('9')) * digits;
    }

protected:
    void resizeEvent(QResizeEvent* event) override
    {
        QPlainTextEdit::resizeEvent(event);
        const auto area = contentsRect();
        gutter_->setGeometry(area.left(), area.top(), GutterWidth(), area.height());
    }

private:
    struct Gutter final : QWidget
    {
        explicit Gutter(NumberedCode* code) : QWidget(code), code(code) {}
        void paintEvent(QPaintEvent* event) override { code->PaintGutter(event->rect()); }
        NumberedCode* code;
    };

    void Fit()
    {
        setViewportMargins(GutterWidth(), 0, 0, 0);
        const auto area = contentsRect();
        gutter_->setGeometry(area.left(), area.top(), GutterWidth(), area.height());
    }

    void PaintGutter(const QRect& area)
    {
        QPainter painter(gutter_);
        auto number = palette().color(QPalette::Text);
        number.setAlpha(110);
        painter.setPen(number);
        painter.setFont(font());
        const int right = gutter_->width() - 8;
        auto block = firstVisibleBlock();
        int top = qRound(blockBoundingGeometry(block).translated(contentOffset()).top());
        while (block.isValid() && top <= area.bottom())
        {
            const int height = qRound(blockBoundingRect(block).height());
            if (block.isVisible() && top + height >= area.top())
                painter.drawText(0, top, right, height, Qt::AlignRight | Qt::AlignVCenter,
                                 QString::number(block.blockNumber() + 1));
            block = block.next();
            top += height;
        }
    }

    Gutter* gutter_;
};

QString FooterTitle(const QString& fileName)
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

/// Lets a value box take a value block dropped on it. It watches the box and
/// the typing boxes inside it, which would otherwise keep the drop to themselves.
class ValueDropTarget final : public QObject
{
public:
    ValueDropTarget(QFrame* box, QColor accent, std::function<void(const std::string&)> drop)
        : QObject(box), box_(box), accent_(std::move(accent)), drop_(std::move(drop))
    {
        box->setAcceptDrops(true);
        box->setProperty("sagaValueDrop", true);
        box->installEventFilter(this);
    }

    void Watch(QWidget& widget) { widget.installEventFilter(this); }

protected:
    bool eventFilter(QObject*, QEvent* event) override
    {
        switch (event->type())
        {
        case QEvent::DragEnter:
        case QEvent::DragMove:
        {
            auto* drag = static_cast<QDragMoveEvent*>(event);
            if (!drag->mimeData()->hasFormat(kValueMime)) return false;
            drag->acceptProposedAction();
            SetHover(true);
            return true;
        }
        case QEvent::DragLeave:
            SetHover(false);
            return false;
        case QEvent::Drop:
        {
            auto* drop = static_cast<QDropEvent*>(event);
            if (!drop->mimeData()->hasFormat(kValueMime)) return false;
            SetHover(false);
            drop->acceptProposedAction();
            DeferDrop(*box_, [handler = drop_](const QMimeData& mime)
            { handler(QString::fromUtf8(mime.data(kValueMime)).toStdString()); }, *drop->mimeData());
            return true;
        }
        default:
            return false;
        }
    }

private:
    void SetHover(bool hover)
    {
        if (hover == hover_) return;
        hover_ = hover;
        if (hover)
        {
            resting_ = box_->styleSheet();
            box_->setStyleSheet(resting_ + QStringLiteral(" QFrame#SagaSlotBox { border: 1px dashed %1; }")
                                               .arg(accent_.name()));
        }
        else
        {
            box_->setStyleSheet(resting_);
        }
    }

    QFrame* box_;
    QColor accent_;
    std::function<void(const std::string&)> drop_;
    QString resting_;
    bool hover_ = false;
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

/// A picture of the view laid over it while the wheel zooms: it grows or
/// shrinks around the pointer at once, and the blocks are built at their
/// new size once the wheel rests.
class ZoomPicture final : public QWidget
{
public:
    ZoomPicture(QWidget* view, QPixmap picture, QColor fill, QPoint around)
        : QWidget(view), picture_(std::move(picture)), fill_(std::move(fill)), around_(around)
    {
        setObjectName(QStringLiteral("SagaBlocksZoomPicture"));
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setGeometry(view->rect());
        show();
    }
    void SetScale(double scale)
    {
        scale_ = scale;
        update();
    }
    [[nodiscard]] double Scale() const noexcept { return scale_; }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.fillRect(rect(), fill_);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.translate(around_);
        painter.scale(scale_, scale_);
        painter.translate(-around_);
        painter.drawPixmap(QPoint(0, 0), picture_);
    }

private:
    QPixmap picture_;
    QColor fill_;
    QPoint around_;
    double scale_ = 1.0;
};

/// The property that pins a stack to a place on the canvas (a QPoint in
/// canvas coordinates). A widget without it flows down the left column.
constexpr const char* kFreePosition = "sagaFreePos";
/// What a stack on the canvas shows (see Print), kept on its widget so the
/// next build can tell whether it changed.
constexpr const char* kStackPrint = "sagaStackPrint";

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

void ClearLayout(QLayout* layout)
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

QFrame* Rule(QWidget* parent, const QColor& color, bool vertical = false)
{
    auto* rule = new QFrame(parent);
    rule->setObjectName(QStringLiteral("SagaBlocksRule"));
    if (vertical) rule->setFixedWidth(1);
    else rule->setFixedHeight(1);
    rule->setStyleSheet(QStringLiteral("background: %1; border: none;").arg(color.name()));
    return rule;
}

std::string ParentOf(const std::string& blockId)
{
    const auto cut = blockId.rfind('/');
    return cut == std::string::npos ? std::string{} : blockId.substr(0, cut);
}

int IndexOf(const std::string& blockId)
{
    const auto cut = blockId.rfind('/');
    if (cut == std::string::npos) return 0;
    try { return std::stoi(blockId.substr(cut + 1)); }
    catch (...) { return 0; }
}

QString EventLabel(const std::string& event)
{
    static const std::map<std::string, const char*> labels = {
        {"OnCreate", "When I appear"}, {"OnStart", "When the game starts"},
        {"OnUpdate", "Forever"}, {"OnDestroy", "When I am removed"},
        {"OnTouch", "When I touch something"}, {"OnTouchEnd", "When I stop touching something"},
        {"OnClick", "When I am clicked"},
        {"OnPlayerJoined", "When a player joins"}, {"OnPlayerLeft", "When a player leaves"}};
    const auto found = labels.find(event);
    return found == labels.end() ? QString::fromStdString(event) : QString::fromLatin1(found->second);
}

QString ReadableType(const std::string& type)
{
    if (type == "float" || type == "int" || type == "double" || type == "long") return QStringLiteral("number");
    if (type == "string") return QStringLiteral("text");
    if (type == "bool") return QStringLiteral("true or false");
    return QString::fromStdString(type);
}

/// A C# name as a game maker reads it: _targetHeight is Target Height,
/// maxHP2 is Max HP 2. A dotted path such as Self.Position stays as written.
QString ReadableName(const std::string& name)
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

/// The C# color of a token or value kind in the dark code look.
QColor CodeTokenColor(const std::string& kind, bool dark = true)
{
    if (!dark)
    {
        // The same kinds, dark enough to read on a light block.
        if (kind == "kw" || kind == "Toggle") return Hex("#7A2E9E");
        if (kind == "num" || kind == "Number" || kind == "Rate") return Hex("#9A4E00");
        if (kind == "str" || kind == "Text") return Hex("#2F6B1A");
        if (kind == "fn") return Hex("#1F5CA8");
        if (kind == "type" || kind == "Color") return Hex("#7A5600");
        if (kind == "var" || kind == "Variable" || kind == "Name") return Hex("#A8323F");
        return Hex("#1F1F1F");
    }
    if (kind == "kw" || kind == "Toggle") return Hex("#C58AE5");
    if (kind == "num" || kind == "Number" || kind == "Rate") return Hex("#D9A066");
    if (kind == "str" || kind == "Text") return Hex("#9BC57E");
    if (kind == "fn") return Hex("#67AEF5");
    if (kind == "type" || kind == "Color") return Hex("#E2BE7A");
    if (kind == "var" || kind == "Variable" || kind == "Name") return Hex("#E07F88");
    return Hex("#C8CCD3");
}

const BehaviorBlock* BlockAtLine(const std::vector<BehaviorBlock>& blocks, int line)
{
    for (const auto& block : blocks)
    {
        if (line < static_cast<int>(block.startLine) || line > static_cast<int>(block.endLine)) continue;
        for (const auto& body : block.bodies)
            if (const auto* inner = BlockAtLine(body.blocks, line)) return inner;
        return &block;
    }
    return nullptr;
}

// What a part of the canvas shows, written out so two can be compared: when
// nothing a stack shows has changed, it stays as it is drawn. The C# lines
// are left out, so a stack whose lines only moved down the file is kept.
void Print(std::string& out, const std::string& text)
{
    out += text;
    out += '\x1f';
}
void Print(std::string& out, long long number) { Print(out, std::to_string(number)); }
void Print(std::string& out, const std::vector<BehaviorBlockToken>& tokens)
{
    Print(out, static_cast<long long>(tokens.size()));
    for (const auto& token : tokens)
    {
        Print(out, token.kind);
        Print(out, token.text);
        Print(out, token.slot);
    }
}
void Print(std::string& out, const std::vector<BehaviorBlockSlot>& inputs)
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
void Print(std::string& out, const std::vector<BehaviorBlockScopeEntry>& scope)
{
    Print(out, static_cast<long long>(scope.size()));
    for (const auto& entry : scope)
    {
        Print(out, entry.name);
        Print(out, entry.type);
        Print(out, entry.kind);
    }
}
void Print(std::string& out, const std::vector<BehaviorBlock>& blocks)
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
void Print(std::string& out, const BehaviorBlockEvent& event)
{
    Print(out, event.id);
    Print(out, event.event);
    Print(out, event.label);
    Print(out, event.kind);
    Print(out, event.scope);
    Print(out, event.blocks);
}
/// The palette's blocks and the value blocks: every stack is drawn with them.
std::string LibraryPrint(const BehaviorBlocksProjection& projection)
{
    std::string out;
    Print(out, static_cast<long long>(projection.palette.size()));
    for (const auto& entry : projection.palette)
    {
        for (const auto* text : {&entry.templateId, &entry.category, &entry.label, &entry.code, &entry.library,
                 &entry.level, &entry.description, &entry.ownerType, &entry.faster, &entry.family, &entry.choice})
            Print(out, *text);
        Print(out, entry.container);
        Print(out, entry.bodies);
        Print(out, entry.inputs);
        Print(out, entry.words);
        Print(out, entry.tokens);
    }
    Print(out, static_cast<long long>(projection.values.size()));
    for (const auto& value : projection.values)
    {
        for (const auto* text : {&value.templateId, &value.category, &value.label, &value.code}) Print(out, *text);
        Print(out, value.condition);
        for (const auto& [kind, text] : value.words)
        {
            Print(out, kind);
            Print(out, text);
        }
    }
    return out;
}
/// Everything a projection shows on the canvas, without its C# lines.
std::string ProjectionPrint(const BehaviorBlocksProjection& projection)
{
    std::string out = LibraryPrint(projection);
    Print(out, projection.documentId);
    Print(out, projection.diagnostic);
    for (const auto& line : projection.libraryDiagnostics) Print(out, line);
    Print(out, static_cast<long long>(projection.behaviors.size()));
    for (const auto& type : projection.behaviors)
    {
        Print(out, type.type);
        for (const auto& event : type.events) Print(out, event);
        Print(out, "|loose");
        for (const auto& stack : type.loose) Print(out, stack);
        Print(out, "|missing");
        for (const auto& missing : type.missingEvents) Print(out, missing);
        Print(out, "|numbers");
        for (const auto& number : type.gameNumbers) Print(out, number);
        Print(out, "|variables");
        for (const auto& variable : type.variables)
        {
            Print(out, variable.id);
            Print(out, variable.name);
            Print(out, variable.type);
            Print(out, variable.constant);
            Print(out, variable.inputs);
        }
    }
    return out;
}

/// Keeps a style sheet that has not changed: setting one, even the same
/// one, restyles every widget under it.
void KeepStyleSheet(QWidget* widget, const QString& sheet)
{
    if (widget && widget->styleSheet() != sheet) widget->setStyleSheet(sheet);
}
} // namespace

BehaviorBlocksCanvas::BehaviorBlocksCanvas(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("SagaBehaviorBlocksCanvas"));
    theme_ = IsDarkTheme() ? BlockTheme::CodeLine : BlockTheme::SwissLabel;
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto* toolbar = new QWidget(this);
    auto* toolbarLayout = new QHBoxLayout(toolbar);
    toolbarLayout->setContentsMargins(14, 8, 14, 8);
    status_ = new QLabel(toolbar);
    status_->setObjectName(QStringLiteral("SagaBlocksStatus"));
    status_->setWordWrap(true);
    themeSelector_ = new QComboBox(toolbar);
    themeSelector_->setObjectName(QStringLiteral("SagaBlocksTheme"));
    themeSelector_->setAccessibleName(QStringLiteral("Block look"));
    themeSelector_->addItem(QStringLiteral("Swiss label"));
    themeSelector_->addItem(QStringLiteral("Code line"));
    themeSelector_->addItem(QStringLiteral("Soft puzzle"));
    themeSelector_->setCurrentIndex(static_cast<int>(theme_));
    // The look is chosen once in Customize Editor > Appearance; the
    // selector stays as the canvas's record of it, out of the way.
    themeSelector_->setVisible(false);
    toolbarLayout->addWidget(status_, 1);
    paletteToggle_ = new QToolButton(toolbar);
    paletteToggle_->setObjectName(QStringLiteral("SagaBlocksPaletteToggle"));
    paletteToggle_->setText(QStringLiteral("Add a block"));
    paletteToggle_->setToolTip(QStringLiteral("Show the blocks you can add"));
    paletteToggle_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    paletteToggle_->setIcon(MakeEditorIcon(EditorIcon::Add, EditorIconSurface::Theme, EditorIconColor::Mono));
    paletteToggle_->setCheckable(true);
    paletteToggle_->setAutoRaise(true);
    paletteToggle_->setVisible(false);
    toolbarLayout->insertWidget(0, paletteToggle_);
    // Beside the C#, the method picker the design shows as "OnUpdate", and
    // a note that the blocks are the file's own code, written back to it.
    eventPicker_ = new MethodPicker(toolbar);
    eventPicker_->setAttribute(Qt::WA_Hover);
    eventPicker_->setObjectName(QStringLiteral("SagaBlocksEventPicker"));
    eventPicker_->setAccessibleName(QStringLiteral("Method"));
    eventPicker_->setToolTip(QStringLiteral("Show the blocks of one method"));
    eventPicker_->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    eventPicker_->setVisible(false);
    toolbarLayout->insertWidget(1, eventPicker_);
    QObject::connect(eventPicker_, &QComboBox::activated, this, [this](int index)
    { ShowEvent(eventPicker_->itemData(index).toString().toStdString()); });
    toolbarLayout->addStretch(0);
    sourceLinked_ = new QLabel(QStringLiteral("Source linked"), toolbar);
    sourceLinked_->setObjectName(QStringLiteral("SagaBlocksSourceLinked"));
    sourceLinked_->setVisible(false);
    toolbarLayout->addWidget(sourceLinked_);
    QObject::connect(paletteToggle_, &QToolButton::toggled, this, [this](bool shown) { SetPaletteShown(shown); });
    layout->addWidget(toolbar);
    QObject::connect(themeSelector_, &QComboBox::currentIndexChanged, this, [this](int index)
    {
        SetTheme(static_cast<BlockTheme>(index));
        if (themeChanged_) themeChanged_(theme_);
    });

    layout->addWidget(Rule(this, ChromeFor(theme_).border));
    chips_ = new QWidget(this);
    chips_->setObjectName(QStringLiteral("SagaBlocksChips"));
    chips_->setAttribute(Qt::WA_StyledBackground);
    chipsLayout_ = new WrapLayout(chips_);
    chipsLayout_->setContentsMargins(14, 10, 14, 10);
    chipsLayout_->setSpacing(6);
    layout->addWidget(chips_);
    chipsRule_ = Rule(this, ChromeFor(theme_).border);
    layout->addWidget(chipsRule_);

    auto* splitter = new QSplitter(Qt::Vertical, this);
    split_ = splitter;
    splitter->setObjectName(QStringLiteral("SagaBlocksSplit"));
    splitter->setChildrenCollapsible(false);
    auto* body = new QWidget(splitter);
    auto* bodyLayout = new QHBoxLayout(body);
    bodyLayout->setContentsMargins(0, 0, 0, 0);
    bodyLayout->setSpacing(0);
    auto* paletteColumn = new QWidget(body);
    paletteColumn_ = paletteColumn;
    paletteColumn->setFixedWidth(300);
    auto* paletteColumnLayout = new QVBoxLayout(paletteColumn);
    paletteColumnLayout->setContentsMargins(0, 0, 0, 0);
    paletteColumnLayout->setSpacing(0);
    paletteSearch_ = new QLineEdit(paletteColumn);
    paletteSearch_->setObjectName(QStringLiteral("SagaBlocksSearch"));
    paletteSearch_->setAccessibleName(QStringLiteral("Find a block"));
    paletteSearch_->setPlaceholderText(QStringLiteral("Find a block, such as move or score"));
    paletteSearch_->setClearButtonEnabled(true);
    auto* searchRow = new QHBoxLayout;
    searchRow->setContentsMargins(14, 12, 10, 0);
    searchRow->addWidget(paletteSearch_);
    paletteColumnLayout->addLayout(searchRow);
    QObject::connect(paletteSearch_, &QLineEdit::textChanged, this,
        [this](const QString& text) { SetPaletteFilter(text); });
    paletteScroll_ = new QScrollArea(paletteColumn);
    paletteScroll_->setWidgetResizable(true);
    paletteScroll_->setFrameShape(QFrame::NoFrame);
    paletteScroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    palette_ = new QWidget(paletteScroll_);
    palette_->setObjectName(QStringLiteral("SagaBlocksPalette"));
    palette_->setAttribute(Qt::WA_StyledBackground);
    paletteLayout_ = new QVBoxLayout(palette_);
    paletteLayout_->setContentsMargins(14, 14, 10, 14);
    paletteLayout_->setSpacing(6);
    paletteLayout_->setAlignment(Qt::AlignTop);
    paletteScroll_->setWidget(palette_);
    // The side list: the categories beside the blocks.
    categoryList_ = new QWidget(paletteColumn);
    categoryList_->setObjectName(QStringLiteral("SagaBlocksCategoryList"));
    categoryList_->setAttribute(Qt::WA_StyledBackground);
    categoryList_->setFixedWidth(144);
    categoryListLayout_ = new QVBoxLayout(categoryList_);
    categoryListLayout_->setContentsMargins(0, 8, 0, 8);
    categoryListLayout_->setSpacing(0);
    categoryListLayout_->setAlignment(Qt::AlignTop);
    // In a short drawer under the scene the list scrolls rather than
    // squeezing its rows.
    categoryScroll_ = new QScrollArea(paletteColumn);
    categoryScroll_->setObjectName(QStringLiteral("SagaBlocksCategoryScroll"));
    categoryScroll_->setWidgetResizable(true);
    categoryScroll_->setFrameShape(QFrame::NoFrame);
    categoryScroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    categoryScroll_->setFixedWidth(144);
    categoryScroll_->setWidget(categoryList_);
    categoryScroll_->setVisible(false);
    addPackage_ = new QToolButton(paletteColumn);
    addPackage_->setObjectName(QStringLiteral("SagaBlocksAddPackage"));
    addPackage_->setText(QStringLiteral("Add package"));
    addPackage_->setToolTip(QStringLiteral("Get more blocks from a package"));
    addPackage_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    addPackage_->setAutoRaise(true);
    addPackage_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    addPackage_->setIcon(MakeEditorIcon(EditorIcon::Package, EditorIconSurface::Theme, EditorIconColor::Category));
    addPackage_->setVisible(false);
    QObject::connect(addPackage_, &QToolButton::clicked, this, [this] { if (openPackages_) openPackages_(); });
    eventsScroll_ = new QScrollArea(body);
    eventsScroll_->setObjectName(QStringLiteral("SagaBlocksEventsScroll"));
    eventsScroll_->setWidgetResizable(true);
    eventsScroll_->setFrameShape(QFrame::NoFrame);
    auto* canvas = new DotCanvas(eventsScroll_);
    canvas->clicked = [this] { Select({}); };
    canvas->tidyUp = [this] { TidyUp(); };
    // A block let go on the empty canvas waits there as a stack of its own,
    // kept in the C# as comment lines so it does not run.
    canvas->dropped = [this](const QMimeData& mime, QPoint at) { DropLoose(mime, at); };
    // Dragging the empty canvas scrolls it, as a sheet of paper moves under a hand.
    canvas->panned = [this](QPoint delta)
    {
        eventsScroll_->horizontalScrollBar()->setValue(eventsScroll_->horizontalScrollBar()->value() - delta.x());
        eventsScroll_->verticalScrollBar()->setValue(eventsScroll_->verticalScrollBar()->value() - delta.y());
    };
    events_ = canvas;
    events_->setObjectName(QStringLiteral("SagaBlocksEvents"));
    eventsLayout_ = new FreeStackLayout(events_);
    eventsLayout_->setContentsMargins(22, 22, 22, 22);
    eventsLayout_->setSpacing(18);
    eventsScroll_->setWidget(events_);
    // The zoom under the canvas: smaller, the size it has, larger.
    zoomBar_ = new QWidget(eventsScroll_);
    zoomBar_->setObjectName(QStringLiteral("SagaBlocksZoom"));
    zoomBar_->setAttribute(Qt::WA_StyledBackground);
    auto* zoomLayout = new QHBoxLayout(zoomBar_);
    zoomLayout->setContentsMargins(2, 2, 2, 2);
    zoomLayout->setSpacing(0);
    const auto zoomButton = [this, zoomLayout](const char* name, const QString& text, const QString& tip)
    {
        auto* button = new QToolButton(zoomBar_);
        button->setObjectName(QString::fromLatin1(name));
        button->setText(text);
        button->setToolTip(tip);
        button->setAccessibleName(tip);
        button->setAutoRaise(true);
        button->setFocusPolicy(Qt::NoFocus);
        zoomLayout->addWidget(button);
        return button;
    };
    auto* zoomOut = zoomButton("saga.blocks.zoom-out", QStringLiteral("\u2212"),
        QStringLiteral("Smaller blocks (Ctrl and the wheel)"));
    zoomLabel_ = zoomButton("saga.blocks.zoom-reset", QStringLiteral("100%"), QStringLiteral("Back to their own size"));
    zoomLabel_->setMinimumWidth(48);
    auto* zoomIn = zoomButton("saga.blocks.zoom-in", QStringLiteral("+"), QStringLiteral("Larger blocks (Ctrl and the wheel)"));
    QObject::connect(zoomOut, &QToolButton::clicked, this, [this] { SetZoom(zoom_ - kZoomStep); });
    QObject::connect(zoomLabel_, &QToolButton::clicked, this, [this] { SetZoom(1.0); });
    QObject::connect(zoomIn, &QToolButton::clicked, this, [this] { SetZoom(zoom_ + kZoomStep); });
    // The value panel stays beside its number as the blocks scroll or the page resizes.
    for (auto* bar : {eventsScroll_->verticalScrollBar(), eventsScroll_->horizontalScrollBar()})
        QObject::connect(bar, &QScrollBar::valueChanged, this, [this] { PlaceValuePanel(); });
    eventsScroll_->viewport()->installEventFilter(this);
    auto* paletteRow = new QHBoxLayout;
    paletteRow->setContentsMargins(0, 0, 0, 0);
    paletteRow->setSpacing(0);
    paletteRow->addWidget(categoryScroll_);
    paletteRow->addWidget(paletteScroll_, 1);
    paletteColumnLayout->addLayout(paletteRow, 1);
    paletteColumnLayout->addWidget(addPackage_);
    bodyLayout->addWidget(paletteColumn);
    bodyLayout->addWidget(Rule(body, ChromeFor(theme_).border, true));
    bodyLayout->addWidget(eventsScroll_, 1);

    footer_ = new QWidget(splitter);
    footer_->setObjectName(QStringLiteral("SagaBlocksFooter"));
    footer_->setAttribute(Qt::WA_StyledBackground);
    auto* footerLayout = new QVBoxLayout(footer_);
    footerLayout->setContentsMargins(22, 12, 22, 12);
    footerLayout->setSpacing(8);
    auto* footerTitles = new QHBoxLayout;
    footerTitle_ = new QLabel(footer_);
    footerTitle_->setObjectName(QStringLiteral("SagaBlocksFooterTitle"));
    footerNote_ = new QLabel(footer_);
    footerNote_->setObjectName(QStringLiteral("SagaBlocksFooterNote"));
    // Long names give way to the code rather than squeezing the blocks.
    footerTitle_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    footerNote_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    footerTitles->addWidget(footerTitle_, 1);
    footerLayout->addLayout(footerTitles);
    // Under the title, the note says which lines the chosen block wrote.
    footerNote_->setVisible(false);
    footerLayout->addWidget(footerNote_);
    code_ = new NumberedCode(footer_);
    code_->setObjectName(QStringLiteral("SagaBlocksCode"));
    code_->setAccessibleName(QStringLiteral("The C# these blocks are"));
    code_->setReadOnly(true);
    code_->setLineWrapMode(QPlainTextEdit::NoWrap);
    code_->setFrameShape(QFrame::NoFrame);
    code_->setFont(MonoFont(12));
    code_->setToolTip(QStringLiteral("Click a block to see the lines it writes, or click a line to find its block. "
                                     "Edit the C# in the C# tab."));
    highlighter_ = new CSharpCodeHighlighter(code_->document());
    footerLayout->addWidget(code_, 1);
    QObject::connect(code_, &QPlainTextEdit::cursorPositionChanged, this, [this]
    {
        if (!movingCodeCursor_) SelectAtLine(code_->textCursor().blockNumber() + 1);
    });
    splitter->addWidget(body);
    splitter->addWidget(footer_);
    // The blocks keep the room; the C# footer gives way first and can be
    // dragged shut when space is short.
    body->setMinimumHeight(180);
    splitter->setCollapsible(0, false);
    splitter->setCollapsible(1, true);
    splitter->setStretchFactor(0, 3);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({520, 200});
    layout->addWidget(splitter, 1);

    auto* remove = new QShortcut(QKeySequence::Delete, this);
    remove->setContext(Qt::WidgetWithChildrenShortcut);
    QObject::connect(remove, &QShortcut::activated, this, [this]
    {
        if (selected_.empty() || selected_.find('/') == std::string::npos) return;
        const auto id = selected_;
        // Events are deleted in C#; blocks and variables here.
        if (!FindBehaviorBlock(projection_, id) && id.find("/@fields/") == std::string::npos) return;
        Select({});
        (void)Apply({.kind = "delete", .blockId = id});
    });
    auto* copy = new QShortcut(QKeySequence::Copy, this);
    copy->setContext(Qt::WidgetWithChildrenShortcut);
    QObject::connect(copy, &QShortcut::activated, this, [this]
    { if (FindBehaviorBlock(projection_, selected_)) CopyBlock(selected_); });
    auto* paste = new QShortcut(QKeySequence::Paste, this);
    paste->setContext(Qt::WidgetWithChildrenShortcut);
    QObject::connect(paste, &QShortcut::activated, this, [this] { (void)PasteClipboard(); });
    auto* duplicate = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_D), this);
    duplicate->setContext(Qt::WidgetWithChildrenShortcut);
    QObject::connect(duplicate, &QShortcut::activated, this, [this]
    {
        if (!FindBehaviorBlock(projection_, selected_)) return;
        (void)Apply({.kind = "duplicate", .blockId = selected_});
    });
    auto* escape = new QShortcut(QKeySequence(Qt::Key_Escape), this);
    escape->setContext(Qt::WidgetWithChildrenShortcut);
    QObject::connect(escape, &QShortcut::activated, this, [this] { Select({}); });

    SetStatus(QStringLiteral("Open a C# behavior to see its blocks."));
    Rebuild();
}

void BehaviorBlocksCanvas::Present(BehaviorBlocksProjection projection)
{
    projection_ = std::move(projection);
    if (!projection_.Succeeded()) SetStatus(QString::fromStdString(projection_.diagnostic));
    else if (projection_.behaviors.empty()) SetStatus(QStringLiteral("This file has no behavior class."));
    else if (!projection_.libraryDiagnostics.empty())
        // A [SagaBlock] method that cannot become a block says why, so its author can fix it.
        SetStatus(QStringLiteral("%1 block definition(s) could not be shown. %2")
                      .arg(projection_.libraryDiagnostics.size())
                      .arg(QString::fromStdString(projection_.libraryDiagnostics.front())));
    else SetStatus({});
    // The same blocks again, as when the scene or the language service
    // changed and the C# did not: the canvas stays as it is drawn, so
    // nothing flickers and nothing moves under the pointer.
    auto shown = ProjectionPrint(projection_);
    if (shownPrint_ && *shownPrint_ == shown)
    {
        ShowCodeLines();
        return;
    }
    shownPrint_ = std::move(shown);
    libraryPrint_ = LibraryPrint(projection_);
    Rebuild();
}

void BehaviorBlocksCanvas::SetSource(const QString& fileName, const QString& text)
{
    sourceName_ = fileName;
    footerTitle_->setText(FooterTitle(fileName));
    FillEventPicker();
    footerTitle_->setToolTip(footerTitle_->text());
    if (code_->toPlainText() != text)
    {
        movingCodeCursor_ = true;
        const auto scroll = code_->verticalScrollBar()->value();
        code_->setPlainText(text);
        code_->verticalScrollBar()->setValue(scroll);
        movingCodeCursor_ = false;
    }
    ShowSelection();
}

void BehaviorBlocksCanvas::SetStatus(const QString& status)
{
    status_->setText(status);
    status_->setStyleSheet(QStringLiteral("color: %1;").arg(ChromeFor(theme_).muted.name()));
    status_->setVisible(!status.isEmpty());
}

void BehaviorBlocksCanvas::SetOperationHandler(OperationHandler handler) { handler_ = std::move(handler); }

void BehaviorBlocksCanvas::SetLineActivated(std::function<void(std::uint32_t)> callback)
{
    lineActivated_ = std::move(callback);
}

void BehaviorBlocksCanvas::SetThemeChanged(std::function<void(BlockTheme)> callback)
{
    themeChanged_ = std::move(callback);
}

void BehaviorBlocksCanvas::SetTheme(BlockTheme theme)
{
    if (theme_ == theme && themeSelector_->currentIndex() == static_cast<int>(theme)) return;
    theme_ = theme;
    const QSignalBlocker blocker(themeSelector_);
    themeSelector_->setCurrentIndex(static_cast<int>(theme));
    Rebuild();
}

void BehaviorBlocksCanvas::FollowEditorTheme()
{
    SetTheme(IsDarkTheme() ? BlockTheme::CodeLine : BlockTheme::SwissLabel);
}

void BehaviorBlocksCanvas::SetPaletteCategory(const std::string& category)
{
    paletteCategory_ = category;
    for (QWidget* holder : {chips_, categoryList_})
        for (auto* chip : holder->findChildren<QToolButton*>())
        {
            const QSignalBlocker blocker(chip);
            chip->setChecked(chip->property("category").toString().toStdString() == category);
        }
    BuildPalette();
}

void BehaviorBlocksCanvas::SetPaletteSideList(bool sideList)
{
    if (sideList_ == sideList) return;
    sideList_ = sideList;
    chips_->setVisible(!sideList && paletteShown_);
    chipsRule_->setVisible(!sideList && paletteShown_);
    if (sideList) SetPaletteShown(true);
    paletteToggle_->setVisible(!sideList && codePlacement_ == BlockCodePlacement::Beside);
    FillEventPicker();
    categoryList_->setVisible(sideList);
    categoryScroll_->setVisible(sideList);
    paletteColumn_->setFixedWidth(sideList ? 420 : 300);
    addPackage_->setVisible(sideList && openPackages_);
    paletteSearch_->setPlaceholderText(sideList ? QStringLiteral("Search blocks")
                                                : QStringLiteral("Find a block, such as move or score"));
    // The list always has one category open, the events first.
    if (sideList && paletteCategory_.empty()) paletteCategory_ = kCategoryIds[kEvents];
    Rebuild();
}

void BehaviorBlocksCanvas::SetPaletteShown(bool shown)
{
    paletteShown_ = shown;
    paletteColumn_->setVisible(shown);
    chips_->setVisible(shown && !sideList_);
    chipsRule_->setVisible(shown && !sideList_);
    if (paletteToggle_->isChecked() != shown)
    {
        const QSignalBlocker quiet(paletteToggle_);
        paletteToggle_->setChecked(shown);
    }
    if (shown && paletteToggle_->isVisible()) paletteSearch_->setFocus();
}

void BehaviorBlocksCanvas::FillEventPicker()
{
    if (!eventPicker_ || !sourceLinked_) return;
    const bool beside = codePlacement_ == BlockCodePlacement::Beside && !sideList_;
    const QSignalBlocker quiet(eventPicker_);
    eventPicker_->clear();
    for (const auto& type : projection_.behaviors)
        for (const auto& event : type.events)
            eventPicker_->addItem(QString::fromStdString(event.event.empty() ? event.label : event.event),
                                  QString::fromStdString(event.id));
    eventPicker_->setVisible(beside && eventPicker_->count() > 0);
    sourceLinked_->setVisible(beside && !sourceName_.isEmpty() && eventPicker_->count() > 0);
    sourceLinked_->setToolTip(QStringLiteral("These blocks are the code of %1, and every change is written back to it.")
                                  .arg(sourceName_));
    sourceLinked_->setStyleSheet(QStringLiteral("color: %1;").arg(ChromeFor(theme_).accent.name()));
    FollowEventPicker();
}

void BehaviorBlocksCanvas::FollowEventPicker()
{
    if (!eventPicker_) return;
    // The picker names the method of the chosen block, else keeps its own choice.
    for (int index = 0; index < eventPicker_->count(); ++index)
    {
        const auto id = eventPicker_->itemData(index).toString().toStdString();
        if (!selected_.empty() && (selected_ == id || selected_.rfind(id + "/", 0) == 0))
        {
            const QSignalBlocker quiet(eventPicker_);
            eventPicker_->setCurrentIndex(index);
            return;
        }
    }
}

QString BehaviorBlocksCanvas::ShownEvent() const
{
    return eventPicker_ && !eventPicker_->isHidden() ? eventPicker_->currentText() : QString();
}

void BehaviorBlocksCanvas::ShowEvent(const std::string& eventId)
{
    if (eventId.empty()) return;
    Select(eventId);
    if (auto* section = events_->findChild<QWidget*>(QString::fromStdString("saga.blocks.event." + eventId)))
        eventsScroll_->ensureWidgetVisible(section, 24, 24);
}

void BehaviorBlocksCanvas::SetOpenPackages(std::function<void()> open)
{
    openPackages_ = std::move(open);
    addPackage_->setVisible(sideList_ && openPackages_);
}

void BehaviorBlocksCanvas::Select(const std::string& blockId)
{
    if (blockId.empty()) HideValuePanel();
    if (blockId != codeSlotOwner_)
    {
        codeSlotOwner_.clear();
        codeSlotIndex_ = -1;
    }
    const bool changed = selected_ != blockId;
    selected_ = blockId;
    ShowSelection();
    if (!changed || selected_.empty())
        return;
    // A line clicked in the C# finds its block even when it is scrolled away.
    QTimer::singleShot(0, this, [this, id = QString::fromStdString(selected_)]
    {
        if (selected_ != id.toStdString()) return;
        for (auto* frame : events_->findChildren<QFrame*>())
            if (frame->property("blockId").toString() == id && frame->isVisible())
            {
                const auto corner = frame->mapTo(events_, QPoint(0, 0));
                auto* bar = eventsScroll_->verticalScrollBar();
                const int top = corner.y();
                const int room = eventsScroll_->viewport()->height();
                if (top < bar->value()) bar->setValue(top - 24);
                else if (top + frame->height() > bar->value() + room)
                    bar->setValue(std::min(top - 24, top + frame->height() - room + 24));
                // Sideways only for a stack dragged out of view; its left edge comes first.
                auto* across = eventsScroll_->horizontalScrollBar();
                const int left = corner.x();
                const int width = eventsScroll_->viewport()->width();
                if (left < across->value() || left + 120 > across->value() + width)
                    across->setValue(std::max(0, left - 24));
                return;
            }
    });
}

void BehaviorBlocksCanvas::Hover(QWidget* frame, bool entered)
{
    std::string id = entered ? frame->property("blockId").toString().toStdString() : std::string{};
    if (!entered)
    {
        // Leaving an inner block goes back to the block around it.
        if (frame->property("blockId").toString().toStdString() != hovered_) return;
        for (auto* outer = frame->parentWidget(); outer && outer != events_; outer = outer->parentWidget())
            if (outer->property("blockId").isValid() && outer->underMouse())
            {
                id = outer->property("blockId").toString().toStdString();
                break;
            }
    }
    if (id == hovered_) return;
    hovered_ = std::move(id);
    ShowCodeLines();
}

bool BehaviorBlocksCanvas::Apply(const BehaviorBlockOperation& operation)
{
    if (!handler_)
    {
        SetStatus(QStringLiteral("Open a C# behavior first."));
        return false;
    }
    // What the gesture changed is drawn again from the C# that comes back,
    // even when it comes back the same, as when the edit was refused.
    for (const auto* id : {&operation.blockId, &operation.parentId})
        if (!id->empty()) touched_.push_back(*id);
    shownPrint_.reset();
    const auto failure = handler_(operation);
    if (failure.empty())
    {
        SetStatus({});
        return true;
    }
    SetStatus(QString::fromStdString(failure));
    status_->setStyleSheet(QStringLiteral("color: %1; font-weight: 600;").arg(ChromeFor(theme_).error.name()));
    return false;
}

std::pair<std::string, std::optional<int>> BehaviorBlocksCanvas::InsertionPoint() const
{
    std::string parent;
    std::optional<int> index;
    if (!selected_.empty())
    {
        if (const auto* block = FindBehaviorBlock(projection_, selected_))
        {
            if (block->container && !block->bodies.empty()) parent = block->bodies.front().id;
            else
            {
                parent = ParentOf(block->id);
                index = IndexOf(block->id) + 1;
            }
        }
        else
        {
            for (const auto& type : projection_.behaviors)
                for (const auto& event : type.events)
                    if (event.id == selected_) parent = event.id;
        }
    }
    if (parent.empty())
        for (const auto& type : projection_.behaviors)
            if (!type.events.empty()) { parent = type.events.front().id; break; }
    return {parent, index};
}

bool BehaviorBlocksCanvas::AddFromPalette(const std::string& templateId, const std::string& parentId)
{
    auto parent = parentId;
    std::optional<int> index;
    if (parent.empty()) std::tie(parent, index) = InsertionPoint();
    if (parent.empty())
    {
        SetStatus(QStringLiteral("Add an event first, such as Forever."));
        return false;
    }
    BehaviorBlockOperation operation{.kind = "insert", .parentId = parent, .templateId = templateId};
    operation.index = index;
    const bool applied = Apply(operation);
    // The next palette block goes after this one.
    if (applied && index) selected_ = parent + "/" + std::to_string(*index);
    return applied;
}

void BehaviorBlocksCanvas::RenameBlock(const std::string& blockId, const std::string& current)
{
    bool accepted = false;
    const auto text = QInputDialog::getText(this, QStringLiteral("Rename variable"),
        QStringLiteral("New name for %1:").arg(QString::fromStdString(current)), QLineEdit::Normal,
        QString::fromStdString(current), &accepted)
                          .trimmed();
    if (!accepted || text.isEmpty() || text.toStdString() == current) return;
    QTimer::singleShot(0, this, [this, blockId, name = text.toStdString()]
    { (void)Apply({.kind = "rename", .blockId = blockId, .name = name}); });
}

void BehaviorBlocksCanvas::ExtractBlock(const std::string& blockId)
{
    bool accepted = false;
    const auto text = QInputDialog::getText(this, QStringLiteral("Move into a function"),
        QStringLiteral("Name of the new function, such as OpenDoor:"), QLineEdit::Normal, {}, &accepted)
                          .trimmed();
    if (!accepted || text.isEmpty()) return;
    QTimer::singleShot(0, this, [this, blockId, name = text.toStdString()]
    { (void)Apply({.kind = "extract", .blockId = blockId, .name = name}); });
}

void BehaviorBlocksCanvas::CopyBlock(const std::string& blockId)
{
    const auto* block = FindBehaviorBlock(projection_, blockId);
    if (!block) return;
    QApplication::clipboard()->setText(QString::fromStdString(block->text.empty() ? block->code : block->text));
    SetStatus(QStringLiteral("Copied. Paste it with Ctrl+V into any event, here or in another behavior."));
}

bool BehaviorBlocksCanvas::PasteClipboard(const std::string& parentId, std::optional<int> index)
{
    const auto text = QApplication::clipboard()->text().trimmed();
    if (text.isEmpty())
    {
        SetStatus(QStringLiteral("Copy a block or some C# first."));
        return false;
    }
    auto parent = parentId;
    if (parent.empty()) std::tie(parent, index) = InsertionPoint();
    if (parent.empty())
    {
        SetStatus(QStringLiteral("Add an event first, such as Forever."));
        return false;
    }
    BehaviorBlockOperation operation{.kind = "paste", .parentId = parent, .value = text.toStdString()};
    operation.index = index;
    const bool applied = Apply(operation);
    if (applied && index) selected_ = parent + "/" + std::to_string(*index);
    return applied;
}

void BehaviorBlocksCanvas::EditNote(const std::string& blockId, const std::string& current)
{
    bool accepted = false;
    const auto title = current.empty() ? QStringLiteral("Add note") : QStringLiteral("Edit note");
    const auto text = QInputDialog::getMultiLineText(this, title,
        QStringLiteral("A note for this block. It is written in the C# as // lines above it;"
                       " leave it empty to remove it."),
        QString::fromStdString(current), &accepted);
    if (!accepted || text.toStdString() == current) return;
    QTimer::singleShot(0, this, [this, blockId, value = text.toStdString()]
    { (void)Apply({.kind = "setNote", .blockId = blockId, .value = value}); });
}

void BehaviorBlocksCanvas::SetStackPositions(std::map<std::string, QPoint> positions)
{
    // Shown by the next Present, which then draws the stacks again even
    // when its blocks are the ones already drawn.
    positions_ = std::move(positions);
    shownPrint_.reset();
}

void BehaviorBlocksCanvas::SetStackPositionsChanged(
    std::function<void(const std::map<std::string, QPoint>&)> callback)
{
    positionsChanged_ = std::move(callback);
}

void BehaviorBlocksCanvas::TidyUp()
{
    if (positions_.empty()) return;
    positions_.clear();
    Rebuild();
    if (positionsChanged_) positionsChanged_(positions_);
}

void BehaviorBlocksCanvas::SetPaletteFilter(const QString& text)
{
    const auto filter = text.trimmed();
    if (filter == paletteFilter_) return;
    paletteFilter_ = filter;
    if (paletteSearch_ && paletteSearch_->text().trimmed() != filter)
    {
        const QSignalBlocker blocker(paletteSearch_);
        paletteSearch_->setText(filter);
    }
    BuildPalette();
}

void BehaviorBlocksCanvas::DropAt(const std::string& parentId, int index, const QByteArray& templateId,
    const QByteArray& blockId)
{
    if (!templateId.isEmpty())
        (void)Apply({.kind = "insert", .parentId = parentId, .templateId = templateId.toStdString(), .index = index});
    else if (!blockId.isEmpty())
        (void)Apply({.kind = "move", .blockId = blockId.toStdString(), .parentId = parentId, .index = index});
}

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
/// The mark of a block's category before its words: a square in the Swiss
/// label, a small drawing in the code line.
void AddMarker(QHBoxLayout* row, QWidget* owner, const Look& look, int category, const char* picture, bool code)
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
QColor PictureColor(const Look& look, const char* picture, bool code)
{
    return look.glyph && picture && !code && look.marker.isValid() ? look.marker : look.text;
}
} // namespace

void BehaviorBlocksCanvas::AddIcon(QLayout* row, QWidget* owner, const char* path, const QColor& color)
{
    // C# reads without pictures.
    if (!path || ShowsCode()) return;
    auto* icon = new Swatch(owner, color, 16, QString::fromLatin1(path));
    icon->setObjectName(QStringLiteral("saga.blocks.icon"));
    AddPart(row, icon);
    AddGap(row, 6);
}

void BehaviorBlocksCanvas::AddTokens(QLayout* row, QWidget* owner, const std::vector<BehaviorBlockToken>& tokens,
    const std::string& ownerId, const std::vector<BehaviorBlockSlot>& inputs, int category, bool hat, bool editable)
{
    // Low depth reads as C#, every other depth as a sentence, in any look.
    const bool code = ShowsCode();
    // Code colors that read on this block: a hat is dark even in a light look.
    const bool onDark = LookFor(theme_, category, hat ? Part::Hat : Part::Block).text.lightness() > 128;
    // Neighbouring tokens of one kind share a label.
    std::vector<BehaviorBlockToken> pieces;
    for (const auto& token : tokens)
    {
        // A picked word is a list of its own: two of them side by side stay two.
        if (!pieces.empty() && token.kind != "slot" && token.kind != "choice" && pieces.back().kind == token.kind)
            pieces.back().text += token.text;
        else
            pieces.push_back(token);
    }
    bool first = true;
    int mark = 0;
    for (auto& piece : pieces)
    {
        if (!code)
        {
            piece.text = QString::fromStdString(piece.text).trimmed().toStdString();
            if (piece.text.empty() && piece.kind != "slot") continue;
        }
        if (!first && !code) AddGap(row, 7);
        // A block reads as a sentence: its first word starts with a capital.
        const bool opening = first && !code && piece.kind != "slot" && piece.kind != "code" &&
            piece.kind != "var" && piece.kind != "num" && piece.kind != "str";
        first = false;
        if (opening && !piece.text.empty())
        {
            auto sentence = QString::fromStdString(piece.text);
            sentence[0] = sentence[0].toUpper();
            piece.text = sentence.toStdString();
        }
        if (piece.kind == "slot")
        {
            if (piece.slot < 0 || piece.slot >= static_cast<int>(inputs.size())) continue;
            auto slot = inputs[static_cast<std::size_t>(piece.slot)];
            if (!editable) slot.editable = false;
            auto* widget = BuildSlot(ownerId, slot, piece.slot, category, owner);
            if (!editable) widget->setAttribute(Qt::WA_TransparentForMouseEvents);
            if (hat && theme_ == BlockTheme::SwissLabel)
                widget->setStyleSheet(widget->styleSheet() + QStringLiteral(
                    " QFrame#SagaSlotBox { background: #2B2B2B; border: 1px solid #444444; }"));
            AddPart(row, widget);
            continue;
        }
        const auto text = QString::fromStdString(piece.text);
        if (!code && piece.kind == "choice")
        {
            AddPart(row, BuildChoice(ownerId, text, category, hat, editable, owner, mark++));
            continue;
        }
        if (!code && (piece.kind == "var" || piece.kind == "num" || piece.kind == "str"))
        {
            // A name or value the block shows but does not edit, in a value box.
            const auto kind = piece.kind == "var" ? "Variable" : piece.kind == "num" ? "Number" : "Text";
            // Blocks read names as words; the Low level keeps the C# name.
            const auto shown = piece.kind == "var" && depth_ != BlockDepth::Low
                ? ReadableName(piece.text).toStdString() : piece.text;
            auto* box = BuildSlot(ownerId, {.name = {}, .kind = kind, .value = shown, .editable = false}, -1,
                category, owner);
            box->setToolTip(shown == piece.text ? QString() : QStringLiteral("In C#: %1").arg(text));
            if (auto* label = box->findChild<QLabel*>()) label->setObjectName({});
            AddPart(row, box);
            continue;
        }
        auto* label = new QLabel(text, owner);
        label->setTextFormat(Qt::PlainText);
        label->setAttribute(Qt::WA_TransparentForMouseEvents);
        if (code)
        {
            label->setFont(MonoFont(13, piece.kind == "kw" ? 600 : 400));
            label->setStyleSheet(QStringLiteral("color: %1;").arg(CodeTokenColor(piece.kind, onDark).name()));
        }
        else if (piece.kind == "code")
        {
            label->setFont(MonoFont(12));
            label->setStyleSheet(QStringLiteral("color: %1;").arg(LookFor(theme_, category, hat ? Part::Hat : Part::Block).text.name()));
        }
        else
        {
            const auto look = LookFor(theme_, category, hat ? Part::Hat : Part::Block);
            const int weight = piece.kind == "kw" || piece.kind == "fn" ? 700 : look.weight;
            label->setFont(SansFont(13, weight));
            label->setStyleSheet(QStringLiteral("color: %1;").arg(look.text.name()));
        }
        AddPart(row, label);
    }
}

QWidget* BehaviorBlocksCanvas::BuildChoice(const std::string& ownerId, const QString& text, int category, bool hat,
    bool editable, QWidget* parent, int mark)
{
    // One block for one job: the word that picks how it works, such as
    // "held" in "when Jump is held", opens the other ways in a list.
    const auto look = LookFor(theme_, category, hat ? Part::Hat : Part::Block);
    const auto* block = editable ? FindBehaviorBlock(projection_, ownerId) : nullptr;
    auto* pick = new QToolButton(parent);
    pick->setObjectName(QStringLiteral("saga.blocks.choice"));
    pick->setText(text + QStringLiteral(" \u25BE"));
    pick->setFont(SansFont(13, 700));
    pick->setStyleSheet(QStringLiteral("QToolButton { color: %1; background: transparent; border: none; padding: 0; }"
        " QToolButton::menu-indicator { image: none; }").arg(look.text.name()));
    // A block with two words to pick, such as which way and how often it
    // moves, lists for each word the blocks that change only that word.
    std::vector<BehaviorBlockChoice> choices;
    if (block)
        for (const auto& choice : block->choices)
            if (choice.mark == mark) choices.push_back(choice);
    if (choices.size() < 2)
    {
        pick->setAttribute(Qt::WA_TransparentForMouseEvents);
        return pick;
    }
    pick->setPopupMode(QToolButton::InstantPopup);
    pick->setCursor(Qt::PointingHandCursor);
    pick->setToolTip(QStringLiteral("Pick another way for this block to work"));
    auto* menu = new QMenu(pick);
    for (const auto& choice : choices)
    {
        auto* action = menu->addAction(QString::fromStdString(choice.choice));
        action->setCheckable(true);
        action->setChecked(choice.templateId == block->templateId);
        if (choice.templateId == block->templateId) continue;
        // The canvas is rebuilt by the edit, so it runs after the menu closes.
        QObject::connect(action, &QAction::triggered, this, [this, id = block->id, templateId = choice.templateId]
        {
            QTimer::singleShot(0, this, [this, id, templateId]
            { (void)Apply({.kind = "swap", .blockId = id, .templateId = templateId}); });
        });
    }
    pick->setMenu(menu);
    return pick;
}

namespace
{
/// Whether a number measures something the value panel can show (defined below).
bool HasMeasure(const BehaviorBlocksProjection& projection, const std::string& ownerId, int slot);
} // namespace

QWidget* BehaviorBlocksCanvas::BuildSlot(const std::string& ownerId, const BehaviorBlockSlot& slot, int index,
    int category, QWidget* parent)
{
    auto* box = new QFrame(parent);
    box->setObjectName(QStringLiteral("SagaSlotBox"));
    box->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    auto* layout = new QHBoxLayout(box);
    layout->setSpacing(0);
    QString boxStyle;
    QColor color;
    QFont font;
    switch (theme_)
    {
    case BlockTheme::SwissLabel:
        boxStyle = QStringLiteral("QFrame#SagaSlotBox { background: #F1F1EE; border: 1px solid #D9D9D4; border-radius: 0px; }");
        layout->setContentsMargins(Z(7), Z(3), Z(7), Z(3));
        color = Hex("#111111");
        font = MonoFont(12);
        break;
    case BlockTheme::SoftPuzzle:
        boxStyle = QStringLiteral("QFrame#SagaSlotBox { background: #FFFFFF; border: none; border-radius: 11px; }");
        layout->setContentsMargins(Z(10), Z(3), Z(10), Z(3));
        color = Hex(kSoftText[category]);
        font = SansFont(12, 600);
        break;
    case BlockTheme::CodeLine:
        boxStyle = QStringLiteral("QFrame#SagaSlotBox { background: #17181B; border: 1px solid #33363D; border-radius: 3px; }");
        layout->setContentsMargins(Z(7), Z(2), Z(7), Z(2));
        color = CodeTokenColor(slot.kind);
        font = MonoFont(12);
        break;
    }
    if (!slot.editable && index >= 0) boxStyle.replace(QStringLiteral("solid"), QStringLiteral("dashed"));
    box->setStyleSheet(boxStyle);
    const auto colorStyle = QStringLiteral("color: %1; background: transparent; border: none; padding: 0px;").arg(color.name());
    const auto name = QString::fromStdString("saga.blocks.slot." + ownerId + "." + std::to_string(index));
    const bool quoted = slot.kind == "Text" && theme_ != BlockTheme::SoftPuzzle;
    const auto addQuote = [&](const char* open, const char* plain)
    {
        auto* quote = new QLabel(ShowsCode() ? QString::fromLatin1(plain) : QString::fromUtf8(open), box);
        quote->setFont(font);
        quote->setStyleSheet(colorStyle);
        quote->setAttribute(Qt::WA_TransparentForMouseEvents);
        layout->addWidget(quote);
    };
    // An edit can rebuild the canvas, which deletes the editor that made it: apply it later.
    auto previous = std::make_shared<std::string>(slot.value);
    const auto commit = [this, ownerId, index, previous](std::string value, std::function<void()> revert)
    {
        if (value == *previous) return;
        const auto before = *previous;
        *previous = value;
        QTimer::singleShot(0, this, [this, ownerId, index, value, before, previous, revert]
        {
            if (Apply({.kind = "setSlot", .blockId = ownerId, .value = value, .slot = index})) return;
            *previous = before;
            if (revert) revert();
        });
    };
    if (quoted) addQuote("\xE2\x80\x9C", "\"");
    ValueDropTarget* valueDrop = nullptr;
    QToolButton* keyPicker = nullptr;
    // A sentence says yes or no where C# says true or false.
    const auto shownValue = [this, &slot]
    {
        if (slot.kind != "Toggle" || ShowsCode() || (slot.value != "true" && slot.value != "false"))
            return QString::fromStdString(slot.value);
        return slot.value == "true" ? QStringLiteral("yes") : QStringLiteral("no");
    };
    if (!slot.editable)
    {
        auto* value = new QLabel(shownValue(), box);
        value->setObjectName(name);
        value->setTextFormat(Qt::PlainText);
        value->setFont(font);
        value->setStyleSheet(colorStyle);
        box->setToolTip(index >= 0 ? QStringLiteral("This value can only be changed in C#.") : QString());
        layout->addWidget(value);
    }
    else if (slot.kind == "Toggle")
    {
        auto* toggle = new QToolButton(box);
        toggle->setObjectName(name);
        toggle->setText(shownValue());
        toggle->setFont(font);
        toggle->setStyleSheet(colorStyle);
        toggle->setCursor(Qt::PointingHandCursor);
        toggle->setToolTip(ShowsCode() ? QStringLiteral("Click to switch between true and false")
                                       : QStringLiteral("Click to switch between yes and no"));
        QObject::connect(toggle, &QToolButton::clicked, this, [commit, current = slot.value]
        { commit(current == "true" ? "false" : "true", {}); });
        layout->addWidget(toggle);
    }
    else if (slot.kind == "Color")
    {
        auto* colors = new QToolButton(box);
        colors->setObjectName(name);
        colors->setText(QString::fromStdString(slot.value));
        colors->setFont(font);
        colors->setStyleSheet(colorStyle + QStringLiteral(" QToolButton::menu-indicator { image: none; }"));
        colors->setPopupMode(QToolButton::InstantPopup);
        colors->setCursor(Qt::PointingHandCursor);
        auto* menu = new QMenu(colors);
        for (const auto* colorName : kColorNames)
        {
            auto* action = menu->addAction(QString::fromLatin1(colorName));
            QObject::connect(action, &QAction::triggered, this, [commit, value = std::string(colorName)]
            { commit(value, {}); });
        }
        colors->setMenu(menu);
        layout->addWidget(colors);
    }
    else
    {
        auto* line = new QLineEdit(QString::fromStdString(slot.value), box);
        line->setObjectName(name);
        line->setFont(font);
        line->setFrame(false);
        line->setStyleSheet(QStringLiteral("QLineEdit { %1 }").arg(colorStyle));
        if (slot.kind == "Expression") line->setToolTip(QStringLiteral("Any C# value, such as score * 2"));
        else if (slot.kind == "Number") line->setToolTip(QStringLiteral("A number, or any C# value such as speed * 2"));
        else if (slot.kind == "Rate") line->setToolTip(QStringLiteral("How much each second, the same at any frame rate"));
        else if (slot.kind == "Variable") line->setToolTip(QStringLiteral("The name of a variable"));
        else if (slot.kind == "Name") line->setToolTip(QStringLiteral("A name for the new variable"));
        // The variables this block can read are offered as the creator types.
        const auto* owner = slot.kind == "Name" ? nullptr : FindBehaviorBlock(projection_, ownerId);
        const bool inputSlot = owner && slot.kind == "Text" && slot.name == "action" &&
            (owner->templateId == "control.if-pressed" || owner->templateId == "control.if-held" ||
             owner->templateId == "control.if-released");
        if (inputSlot)
        {
            line->setToolTip(QStringLiteral("Type a key like W, Space or Shift, or an action like Jump. "
                                            "A project action with the same name takes priority."));
            keyPicker = new QToolButton(box);
            keyPicker->setObjectName(QStringLiteral("saga.blocks.keyPicker"));
            keyPicker->setText(QStringLiteral("\u25BE"));
            keyPicker->setAccessibleName(QStringLiteral("Choose a keyboard key"));
            keyPicker->setToolTip(QStringLiteral("Choose a key or type an action in the box"));
            keyPicker->setStyleSheet(QStringLiteral("QToolButton { %1 padding: 0; }"
                " QToolButton::menu-indicator { image: none; }").arg(colorStyle));
            keyPicker->setCursor(Qt::PointingHandCursor);
            keyPicker->setPopupMode(QToolButton::InstantPopup);
            auto* keys = new QMenu(keyPicker);
            const auto addKeys = [keys](QMenu* group, std::initializer_list<const char*> labels)
            {
                if (group == keys && !keys->actions().isEmpty()) keys->addSeparator();
                for (const auto* label : labels) group->addAction(QString::fromLatin1(label));
            };
            addKeys(keys, {"W", "A", "S", "D", "Space"});
            addKeys(keys, {"Up", "Down", "Left", "Right"});
            addKeys(keys->addMenu(QStringLiteral("More keys")), {"Enter", "Escape", "Tab", "Backspace",
                "Shift", "Ctrl", "Alt", "Delete", "Home", "End", "PageUp", "PageDown"});
            QObject::connect(keys, &QMenu::triggered, line, [line](QAction* action)
            {
                if (action->menu() || action->isSeparator()) return;
                line->setText(action->text());
                Q_EMIT line->editingFinished();
            });
            keyPicker->setMenu(keys);
        }
        else if (owner && !owner->scope.empty())
        {
            QStringList names;
            for (const auto& entry : owner->scope) names << QString::fromStdString(entry.name);
            auto* completer = new QCompleter(names, line);
            completer->setCaseSensitivity(Qt::CaseInsensitive);
            line->setCompleter(completer);
            line->setToolTip(
                line->toolTip() + QStringLiteral("\nCan use: %1").arg(names.join(QStringLiteral(", "))));
        }
        const auto fit = [line]
        {
            const auto width = line->fontMetrics().horizontalAdvance(line->text().isEmpty() ? QStringLiteral("00")
                                                                                             : line->text());
            line->setFixedWidth(std::clamp(width + 6, 18, 360));
        };
        fit();
        QObject::connect(line, &QLineEdit::textChanged, line, fit);
        // With the side list a number that measures something (a turn, a
        // distance, a time) opens its value panel when it is chosen; x, y and z do not.
        // Any box, chosen, also boxes its value in the C# beside the blocks.
        line->setProperty("sagaValueOwner", QString::fromStdString(ownerId));
        line->setProperty("sagaValueSlot", index);
        line->setProperty("sagaValuePanel",
            sideList_ && (slot.kind == "Number" || slot.kind == "Rate") && HasMeasure(projection_, ownerId, index));
        line->installEventFilter(this);
        QPointer<QLineEdit> guard(line);
        QObject::connect(line, &QLineEdit::editingFinished, this, [guard, commit, previous]
        {
            if (!guard) return;
            commit(guard->text().toStdString(), [guard, previous]
            { if (guard) guard->setText(QString::fromStdString(*previous)); });
        });
        layout->addWidget(line);
        // A value box can take a value block: its menu offers them, conditions
        // first in a box that holds a condition. Text and names keep their own menu.
        if ((slot.kind == "Number" || slot.kind == "Rate" || slot.kind == "Expression") && !projection_.values.empty())
        {
            // A value block dragged from the palette drops onto the box too.
            valueDrop = new ValueDropTarget(box, ChromeFor(theme_).accent, [guard, commit, previous](const std::string& code)
            {
                if (guard) guard->setText(QString::fromStdString(code));
                commit(code, [guard, previous] { if (guard) guard->setText(QString::fromStdString(*previous)); });
            });
            line->setContextMenuPolicy(Qt::CustomContextMenu);
            line->setToolTip(line->toolTip() + QStringLiteral("\nRight-click to use a value block, or drag one here"));
            const bool condition = slot.valueCondition || slot.name == "condition" || slot.name == "first" ||
                slot.name == "second";
            QObject::connect(line, &QLineEdit::customContextMenuRequested, this,
                [this, guard, commit, previous, condition](const QPoint& at)
            {
                if (!guard) return;
                auto* menu = guard->createStandardContextMenu();
                menu->setAttribute(Qt::WA_DeleteOnClose);
                menu->addSeparator();
                auto* values = menu->addMenu(QStringLiteral("Use a value block"));
                values->setObjectName(QStringLiteral("saga.blocks.values"));
                for (const bool conditions : {condition, !condition})
                    for (const auto& value : projection_.values)
                    {
                        if (value.condition != conditions) continue;
                        QStringList words;
                        for (const auto& [kind, text] : value.words)
                            words << (kind == "value" ? QStringLiteral("[%1]").arg(QString::fromStdString(text))
                                                      : QString::fromStdString(text));
                        auto* action = values->addAction(words.join(QLatin1Char(' ')));
                        action->setProperty("sagaValueBlock", QString::fromStdString(value.templateId));
                        action->setToolTip(QString::fromStdString(value.code));
                        QObject::connect(action, &QAction::triggered, this, [guard, commit, previous, code = value.code]
                        {
                            if (guard) guard->setText(QString::fromStdString(code));
                            commit(code, [guard, previous]
                            { if (guard) guard->setText(QString::fromStdString(*previous)); });
                        });
                    }
                menu->popup(guard->mapToGlobal(at));
            });
        }
        // A value whose C# is a known value reads as that value block, round
        // for a value and square for a condition; choosing it opens its C#.
        if (!slot.valueWords.empty() && !ShowsCode())
        {
            boxStyle.replace(QRegularExpression(QStringLiteral("border-radius: \\d+px")),
                slot.valueCondition ? QStringLiteral("border-radius: 2px") : QStringLiteral("border-radius: 9px"));
            box->setStyleSheet(boxStyle);
            line->hide();
            const auto font = SansFont(12, slot.valueCondition ? 700 : 500);
            const auto csharp = QStringLiteral("In C#: %1\nClick to edit it").arg(QString::fromStdString(slot.value));
            std::size_t valueCount = 0;
            for (const auto& word : slot.valueWords) valueCount += word.first == "value" ? 1 : 0;
            // A value inside that is text or a number is typed in place; the
            // rest of the value block opens its C#.
            const bool inPlace = valueCount > 0 && slot.valueParts.size() == valueCount;
            QWidget* shownWidget = nullptr;
            std::vector<QToolButton*> openers;
            if (inPlace)
            {
                auto* parts = new QWidget(box);
                parts->setObjectName(QStringLiteral("saga.blocks.value"));
                parts->setProperty("sagaValueBlock", QString::fromStdString(slot.valueBlock));
                auto* row = new QHBoxLayout(parts);
                row->setContentsMargins(0, 0, 0, 0);
                row->setSpacing(4);
                std::size_t part = 0;
                for (const auto& [kind, text] : slot.valueWords)
                {
                    if (kind != "value")
                    {
                        auto* word = new QToolButton(parts);
                        word->setText(QString::fromStdString(text));
                        word->setFont(font);
                        word->setStyleSheet(colorStyle);
                        word->setCursor(Qt::IBeamCursor);
                        word->setToolTip(csharp);
                        openers.push_back(word);
                        row->addWidget(word);
                        continue;
                    }
                    const auto where = slot.valueParts[part++];
                    if (where.kind == "Expression")
                    {
                        auto* code = new QLabel(QStringLiteral("[%1]").arg(QString::fromStdString(text)), parts);
                        code->setFont(MonoFont(12));
                        code->setStyleSheet(colorStyle);
                        row->addWidget(code);
                        continue;
                    }
                    auto* inner = new QLineEdit(QString::fromStdString(text), parts);
                    inner->setObjectName(QStringLiteral("saga.blocks.value.part"));
                    inner->setFont(MonoFont(12));
                    inner->setFrame(false);
                    inner->setStyleSheet(QStringLiteral("QLineEdit { %1 border-bottom: 1px solid %2; }")
                        .arg(colorStyle, color.name()));
                    inner->setToolTip(where.kind == "Text" ? QStringLiteral("Text inside this value")
                                                           : QStringLiteral("A number inside this value"));
                    const auto fitInner = [inner]
                    {
                        const auto width = inner->fontMetrics().horizontalAdvance(
                            inner->text().isEmpty() ? QStringLiteral("00") : inner->text());
                        inner->setFixedWidth(std::clamp(width + 6, 18, 240));
                    };
                    fitInner();
                    QObject::connect(inner, &QLineEdit::textChanged, inner, fitInner);
                    QPointer<QLineEdit> innerGuard(inner);
                    QObject::connect(inner, &QLineEdit::editingFinished, this,
                        [innerGuard, guard, commit, previous, where, kind = where.kind, before = text]
                    {
                        if (!innerGuard || innerGuard->text().toStdString() == before) return;
                        auto typed = innerGuard->text();
                        if (kind == "Number" && typed.trimmed().isEmpty()) return;
                        if (kind == "Text")
                        {
                            typed.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
                            typed.replace(QLatin1Char('"'), QStringLiteral("\\\""));
                            typed.replace(QLatin1Char('\n'), QStringLiteral("\\n"));
                            typed = QLatin1Char('"') + typed + QLatin1Char('"');
                        }
                        // The box's C# with only this value changed; offsets count UTF-16 units, as QString does.
                        auto code = QString::fromStdString(*previous);
                        if (where.start < 0 || where.start + where.length > code.size()) return;
                        code.replace(where.start, where.length, typed);
                        if (guard) guard->setText(code);
                        commit(code.toStdString(), [guard, previous]
                        { if (guard) guard->setText(QString::fromStdString(*previous)); });
                    });
                    row->addWidget(inner);
                }
                layout->addWidget(parts);
                shownWidget = parts;
            }
            else
            {
                QStringList words;
                for (const auto& [kind, text] : slot.valueWords)
                    words << (kind == "value" ? QStringLiteral("[%1]").arg(QString::fromStdString(text))
                                              : QString::fromStdString(text));
                auto* value = new QToolButton(box);
                value->setObjectName(QStringLiteral("saga.blocks.value"));
                value->setProperty("sagaValueBlock", QString::fromStdString(slot.valueBlock));
                value->setText(words.join(QLatin1Char(' ')));
                value->setFont(font);
                value->setCursor(Qt::IBeamCursor);
                value->setToolTip(csharp);
                value->setStyleSheet(colorStyle);
                openers.push_back(value);
                layout->addWidget(value);
                shownWidget = value;
            }
            // One value block for one job: its other words, such as down or up, in a list.
            QPointer<QToolButton> pick;
            if (slot.valueChoices.size() > 1)
            {
                pick = new QToolButton(box);
                pick->setObjectName(QStringLiteral("saga.blocks.value.choice"));
                pick->setText(QStringLiteral("\u25BE"));
                pick->setFont(SansFont(12, 700));
                pick->setStyleSheet(colorStyle + QStringLiteral(" QToolButton::menu-indicator { image: none; }"));
                pick->setPopupMode(QToolButton::InstantPopup);
                pick->setCursor(Qt::PointingHandCursor);
                pick->setToolTip(QStringLiteral("Pick another way for this value"));
                auto* menu = new QMenu(pick);
                for (const auto& choice : slot.valueChoices)
                {
                    auto* action = menu->addAction(QString::fromStdString(choice.choice));
                    action->setCheckable(true);
                    action->setChecked(choice.templateId == slot.valueBlock);
                    if (choice.templateId == slot.valueBlock) continue;
                    QObject::connect(action, &QAction::triggered, this, [guard, commit, previous, code = choice.code]
                    {
                        if (guard) guard->setText(QString::fromStdString(code));
                        commit(code, [guard, previous]
                        { if (guard) guard->setText(QString::fromStdString(*previous)); });
                    });
                }
                pick->setMenu(menu);
                layout->addWidget(pick);
            }
            QPointer<QWidget> shown(shownWidget);
            for (auto* opener : openers)
                QObject::connect(opener, &QToolButton::clicked, this, [guard, shown, pick]
                {
                    if (!guard || !shown) return;
                    if (pick) pick->hide();
                    shown->hide();
                    guard->show();
                    guard->setFocus();
                    guard->selectAll();
                });
            QObject::connect(line, &QLineEdit::editingFinished, this, [guard, shown, pick, previous]
            {
                // Left as it was: the box reads as its value block again.
                if (!guard || !shown || guard->text().toStdString() != *previous) return;
                guard->hide();
                shown->show();
                if (pick) pick->show();
            });
        }
    }
    if (quoted) addQuote("\xE2\x80\x9D", "\"");
    if (keyPicker) layout->addWidget(keyPicker);
    if (valueDrop)
        for (auto* typing : box->findChildren<QLineEdit*>()) valueDrop->Watch(*typing);
    return box;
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

/// The name a let block declares, read from its words.
std::string DeclaredName(const BehaviorBlock& block)
{
    for (const auto& token : block.words)
        if (token.kind == "var") return token.text;
    return {};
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

void BehaviorBlocksCanvas::SetCodePlacement(BlockCodePlacement placement)
{
    if (!split_ || !footer_)
        return;
    codePlacement_ = placement;
    footer_->setVisible(placement != BlockCodePlacement::Hidden);
    // Beside its C#, the palette waits behind "Add a block" (the side list stays open).
    paletteToggle_->setVisible(placement == BlockCodePlacement::Beside && !sideList_);
    SetPaletteShown(placement != BlockCodePlacement::Beside || sideList_);
    FillEventPicker();
    if (placement == BlockCodePlacement::Beside)
    {
        split_->setOrientation(Qt::Horizontal);
        split_->setStretchFactor(0, 3);
        split_->setStretchFactor(1, 2);
        // Blocks get three parts and their C# two, once the split has its width.
        const auto share = [split = QPointer<QSplitter>(split_)]
        {
            if (!split || split->orientation() != Qt::Horizontal) return;
            const int whole = std::max(5, split->width() - split->handleWidth());
            split->setSizes({whole * 3 / 5, whole - whole * 3 / 5});
        };
        share();
        QTimer::singleShot(0, this, share);
    }
    else if (placement == BlockCodePlacement::Below)
    {
        split_->setOrientation(Qt::Vertical);
        split_->setStretchFactor(0, 3);
        split_->setStretchFactor(1, 1);
        split_->setSizes({520, 200});
    }
}

void BehaviorBlocksCanvas::SetGameNumberMaker(std::function<std::string(const std::string&)> make)
{
    makeGameNumber_ = std::move(make);
}

void BehaviorBlocksCanvas::SetStackLetGoOutside(
    std::function<std::string(QPoint, const std::string&, const std::string&)> copy)
{
    stackLetGoOutside_ = std::move(copy);
}

void BehaviorBlocksCanvas::SetWatcher(std::function<std::string(const Watch&)> watch)
{
    watch_ = std::move(watch);
    Rebuild();
}

void BehaviorBlocksCanvas::SetWatched(std::vector<std::string> keys)
{
    if (keys == watched_) return;
    watched_ = std::move(keys);
    Rebuild();
}

QToolButton* BehaviorBlocksCanvas::WatchButton(QWidget* parent, const std::string& type, const std::string& name,
                                               bool gameNumber, bool whole)
{
    const auto key = (gameNumber ? std::string("@game") : type) + "/" + name;
    const bool shown = std::find(watched_.begin(), watched_.end(), key) != watched_.end();
    auto* eye = new QToolButton(parent);
    eye->setObjectName(QString::fromStdString("saga.blocks.watch." + key));
    eye->setCheckable(true);
    eye->setChecked(shown);
    eye->setAutoRaise(true);
    eye->setToolButtonStyle(Qt::ToolButtonIconOnly);
    eye->setIcon(MakeEditorIcon(shown ? EditorIcon::Visible : EditorIcon::Hidden, EditorIconSurface::Theme,
        EditorIconColor::Mono, 14));
    eye->setAccessibleName(QStringLiteral("Show %1 while playing").arg(QString::fromStdString(name)));
    eye->setToolTip(shown
        ? QStringLiteral("Shown in the top left corner while playing. Click to take it off.")
        : QStringLiteral("Show this value in the top left corner while playing."));
    QObject::connect(eye, &QToolButton::clicked, this, [this, type, name, gameNumber, shown, whole]
    {
        QTimer::singleShot(0, this, [this, type, name, gameNumber, shown, whole]
        {
            if (!watch_) return;
            const auto failure = watch_({type, name, gameNumber, !shown, whole});
            SetStatus(!failure.empty() ? QString::fromStdString(failure)
                : !shown ? QStringLiteral("%1 shows in the top left corner while playing.")
                    .arg(QString::fromStdString(name))
                : QStringLiteral("%1 is off the screen.").arg(QString::fromStdString(name)));
        });
    });
    return eye;
}

void BehaviorBlocksCanvas::SetGameNumbers(std::vector<std::string> names)
{
    if (names == gameNumbers_) return;
    gameNumbers_ = std::move(names);
    Rebuild();
}

void BehaviorBlocksCanvas::SetObjectScripts(std::vector<std::string> names, int current,
    std::function<void(std::size_t)> open, std::function<std::string(std::size_t)> remove)
{
    const bool binsChange = static_cast<bool>(remove) != static_cast<bool>(removeObjectScript_);
    removeObjectScript_ = std::move(remove);
    if (names == objectScripts_ && current == currentObjectScript_ && !binsChange)
    {
        openObjectScript_ = std::move(open);
        return;
    }
    objectScripts_ = std::move(names);
    currentObjectScript_ = current;
    openObjectScript_ = std::move(open);
    Rebuild();
}

void BehaviorBlocksCanvas::BuildObjectScripts()
{
    // One row of the object's scripts, each a C# file of its own: the one
    // shown is marked, a click opens another.
    if (objectScripts_.empty()) return;
    const auto chrome = ChromeFor(theme_);
    auto* row = new QWidget(events_);
    row->setObjectName(QStringLiteral("saga.blocks.object-scripts"));
    auto* layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 4);
    layout->setSpacing(6);
    auto* heading = new QLabel(QStringLiteral("SCRIPTS"), row);
    heading->setObjectName(QStringLiteral("SagaBlocksMuted"));
    layout->addWidget(heading);
    for (std::size_t index = 0; index < objectScripts_.size(); ++index)
    {
        auto* chip = new QToolButton(row);
        chip->setObjectName(QString::fromStdString("saga.blocks.object-script." + std::to_string(index)));
        chip->setText(ReadableName(objectScripts_[index]));
        chip->setToolTip(QStringLiteral("In C#: %1.cs").arg(QString::fromStdString(objectScripts_[index])));
        chip->setCheckable(true);
        chip->setChecked(static_cast<int>(index) == currentObjectScript_);
        chip->setFont(SansFont(12, chip->isChecked() ? 700 : 500));
        chip->setStyleSheet(QStringLiteral("QToolButton { color: %1; background: transparent; border: 1px solid %2;"
            " padding: 3px 9px; } QToolButton:checked { color: %3; border-color: %3; }")
            .arg(chrome.muted.name(), chrome.panel.name(), chrome.text.name()));
        QObject::connect(chip, &QToolButton::clicked, this, [this, index]
        {
            // Opening the script draws this canvas again.
            QTimer::singleShot(0, this, [this, index] { if (openObjectScript_) openObjectScript_(index); });
        });
        layout->addWidget(chip);
        if (!removeObjectScript_) continue;
        // The bin takes the script off this object, in one undo step; its C# file stays.
        auto* bin = new QToolButton(row);
        bin->setObjectName(QString::fromStdString("saga.blocks.object-script." + std::to_string(index) + ".remove"));
        bin->setIcon(MakeEditorIcon(EditorIcon::Delete, EditorIconSurface::Theme, EditorIconColor::Mono, 14));
        bin->setText(QStringLiteral("\u00D7"));
        bin->setToolButtonStyle(Qt::ToolButtonIconOnly);
        bin->setAutoRaise(true);
        bin->setAccessibleName(QStringLiteral("Take %1 off this object").arg(ReadableName(objectScripts_[index])));
        bin->setToolTip(QStringLiteral("Take this script off the object. Its C# file stays in Scripts, and Undo brings it back."));
        QObject::connect(bin, &QToolButton::clicked, this, [this, index]
        {
            QTimer::singleShot(0, this, [this, index]
            {
                if (!removeObjectScript_) return;
                if (const auto failure = removeObjectScript_(index); !failure.empty())
                    SetStatus(QString::fromStdString(failure));
            });
        });
        layout->addWidget(bin);
        layout->addSpacing(4);
    }
    layout->addStretch(1);
    eventsLayout_->addWidget(row);
}

void BehaviorBlocksCanvas::SetNewScriptHandler(std::function<std::string()> handler)
{
    newScript_ = std::move(handler);
    Rebuild();
}

void BehaviorBlocksCanvas::SetDepth(BlockDepth depth)
{
    if (depth == depth_)
        return;
    depth_ = depth;
    // Low depth draws every block as its C#, the others as sentences.
    Rebuild();
}

void BehaviorBlocksCanvas::BuildVariables(const BehaviorBlocksType& type, QLayout* layout)
{
    const auto chrome = ChromeFor(theme_);
    auto* section = new QWidget(events_);
    section->setObjectName(QString::fromStdString("saga.blocks.variables." + type.type));
    auto* sectionLayout = new QVBoxLayout(section);
    sectionLayout->setContentsMargins(0, 0, 0, 0);
    sectionLayout->setSpacing(chrome.gap);
    auto* heading = new QLabel(QStringLiteral("VARIABLES"), section);
    heading->setObjectName(QStringLiteral("SagaBlocksMuted"));
    heading->setFont(SansFont(11, 600));
    sectionLayout->addWidget(heading);
    for (const auto& variable : type.variables)
    {
        const auto look = LookFor(theme_, kVariables, Part::Block);
        auto* frame = new BlockFrame(section, look, chrome.accent, {}, {});
        frame->setObjectName(QStringLiteral("SagaVariable"));
        frame->setProperty("blockId", QString::fromStdString(variable.id));
        frame->setToolTip(QStringLiteral("%1 %2").arg(QString::fromStdString(variable.type), QString::fromStdString(variable.name)));
        auto* row = new QHBoxLayout(frame);
        row->setContentsMargins(look.padLeft, 0, look.padRight, look.notch ? 6 : 0);
        row->setSpacing(0);
        if (look.marker.isValid())
        {
            row->addWidget(new Swatch(frame, look.marker, look.glyph ? 14 : 8,
                look.glyph ? QString::fromLatin1(kGlyphs[kVariables]) : QString()));
            row->addSpacing(7);
        }
        std::vector<BehaviorBlockToken> tokens;
        if (ShowsCode())
        {
            if (variable.constant) tokens.push_back({"kw", "const ", -1});
            tokens.push_back({"type", variable.type + " ", -1});
            tokens.push_back({"var", variable.name, -1});
            if (!variable.inputs.empty()) tokens.insert(tokens.end(), {{"p", " = ", -1}, {"slot", {}, 0}});
        }
        else
        {
            tokens.push_back({"kw", variable.constant ? "constant" : "variable", -1});
            tokens.push_back({"var", variable.name, -1});
            if (!variable.inputs.empty()) tokens.insert(tokens.end(), {{"w", "starts at", -1}, {"slot", {}, 0}});
            tokens.push_back({"w", "(" + ReadableType(variable.type).toStdString() + ")", -1});
        }
        AddTokens(row, frame, tokens, variable.id, variable.inputs, kVariables, false, true);
        // Numbers can be watched while playing.
        if (watch_ && !variable.constant &&
            (variable.type == "float" || variable.type == "int" || variable.type == "double"))
        {
            row->addSpacing(6);
            row->addWidget(WatchButton(frame, type.type, variable.name, false, variable.type == "int"));
        }
        frame->clicked = [this, id = variable.id] { Select(id); };
        frame->hovered = [this, frame](bool entered) { Hover(frame, entered); };
        frame->doubleClicked = [this, id = variable.id] { if (lineActivated_) lineActivated_(LinesOf(id).first); };
        frame->setContextMenuPolicy(Qt::CustomContextMenu);
        QObject::connect(frame, &QWidget::customContextMenuRequested, frame,
            [this, frame, id = variable.id, name = variable.name](const QPoint& point)
            {
                const auto line = LinesOf(id).first;
                QMenu menu(frame);
                auto* show = menu.addAction(QStringLiteral("Show in C#"));
                auto* rename = menu.addAction(QStringLiteral("Rename..."));
                menu.addSeparator();
                auto* remove = menu.addAction(QStringLiteral("Delete variable"));
                const auto* chosen = menu.exec(frame->mapToGlobal(point));
                if (chosen == show && lineActivated_) lineActivated_(line);
                else if (chosen == rename) RenameBlock(id, name);
                else if (chosen == remove)
                    QTimer::singleShot(0, this, [this, id] { (void)Apply({.kind = "delete", .blockId = id}); });
            });
        sectionLayout->addWidget(frame, 0, Qt::AlignLeft);
    }

    // Game numbers have no declaration: the list is the names this behavior
    // uses and those the game starts, each once.
    std::vector<std::string> numbers = type.gameNumbers;
    for (const auto& name : gameNumbers_)
        if (std::find(numbers.begin(), numbers.end(), name) == numbers.end()) numbers.push_back(name);
    for (const auto& number : numbers)
    {
        const auto look = LookFor(theme_, kVariables, Part::Block);
        auto* frame = new BlockFrame(section, look, chrome.accent, {}, {});
        frame->setObjectName(QStringLiteral("SagaGameNumber"));
        frame->setProperty("gameNumber", QString::fromStdString(number));
        frame->setToolTip(QStringLiteral("Every behavior and every player sees the same %1.")
            .arg(QString::fromStdString(number)));
        auto* row = new QHBoxLayout(frame);
        row->setContentsMargins(look.padLeft, 0, look.padRight, look.notch ? 6 : 0);
        row->setSpacing(0);
        if (look.marker.isValid())
        {
            row->addWidget(new Swatch(frame, look.marker, look.glyph ? 14 : 8,
                look.glyph ? QString::fromLatin1(kGlyphs[kVariables]) : QString()));
            row->addSpacing(7);
        }
        std::vector<BehaviorBlockToken> tokens;
        if (ShowsCode())
            tokens = {{"type", "Shared", -1}, {"p", "[", -1}, {"str", "\"" + number + "\"", -1}, {"p", "]", -1}};
        else
            tokens = {{"kw", "game number", -1}, {"var", number, -1}, {"w", "(every player)", -1}};
        AddTokens(row, frame, tokens, {}, {}, kVariables, false, true);
        if (watch_)
        {
            row->addSpacing(6);
            row->addWidget(WatchButton(frame, type.type, number, true));
        }
        sectionLayout->addWidget(frame, 0, Qt::AlignLeft);
    }

    auto* make = new QToolButton(section);
    make->setObjectName(QStringLiteral("SagaBlocksTextButton"));
    make->setProperty("action", QString::fromStdString("saga.blocks.make-variable." + type.type));
    make->setAccessibleName(QStringLiteral("Make a variable"));
    make->setText(QStringLiteral("+ Make a variable"));
    make->setFont(SansFont(12, 500));
    auto* form = new QWidget(section);
    form->setObjectName(QString::fromStdString("saga.blocks.variable-form." + type.type));
    auto* formLayout = new QHBoxLayout(form);
    formLayout->setContentsMargins(0, 0, 0, 0);
    formLayout->setSpacing(6);
    auto* name = new QLineEdit(form);
    name->setObjectName(QStringLiteral("SagaBlocksVariableName"));
    name->setAccessibleName(QStringLiteral("New variable name"));
    name->setPlaceholderText(QStringLiteral("name, such as score"));
    name->setFixedWidth(170);
    auto* kind = new QComboBox(form);
    kind->setObjectName(QString::fromStdString("saga.blocks.variable-kind." + type.type));
    kind->addItem(QStringLiteral("number"), QStringLiteral("Number"));
    kind->addItem(QStringLiteral("text"), QStringLiteral("Text"));
    kind->addItem(QStringLiteral("true or false"), QStringLiteral("Toggle"));
    kind->addItem(QStringLiteral("list of numbers"), QStringLiteral("NumberList"));
    kind->addItem(QStringLiteral("list of texts"), QStringLiteral("TextList"));
    // For this object: a field of the behavior. For every player: a game number.
    auto* owner = new QComboBox(form);
    owner->setObjectName(QString::fromStdString("saga.blocks.variable-owner." + type.type));
    owner->setAccessibleName(QStringLiteral("Who the variable is for"));
    owner->addItem(QStringLiteral("for this object"), QStringLiteral("object"));
    owner->addItem(QStringLiteral("for every player"), QStringLiteral("game"));
    auto* add = new QPushButton(QStringLiteral("Add"), form);
    add->setObjectName(QStringLiteral("SagaBlocksTextButton"));
    add->setProperty("action", QString::fromStdString("saga.blocks.variable-add." + type.type));
    formLayout->addWidget(name);
    formLayout->addWidget(kind);
    formLayout->addWidget(owner);
    formLayout->addWidget(add);
    form->setVisible(false);
    QObject::connect(make, &QToolButton::clicked, form, [form, name]
    {
        form->setVisible(!form->isVisible());
        if (form->isVisible()) name->setFocus();
    });
    const auto submit = [this, name, kind, owner, typeName = type.type]
    {
        const auto value = name->text().trimmed().toStdString();
        if (value.empty())
        {
            SetStatus(QStringLiteral("Type a name for the variable."));
            return;
        }
        const auto valueKind = kind->currentData().toString().toStdString();
        if (owner->currentData().toString() == QStringLiteral("game"))
        {
            if (valueKind != "Number")
            {
                SetStatus(QStringLiteral("Every player can share numbers only; pick number."));
                return;
            }
            QTimer::singleShot(0, this, [this, typeName, value]
            {
                const auto made = QStringLiteral("%1 is a game number: every player sees the same one.")
                    .arg(QString::fromStdString(value));
                if (!makeGameNumber_)
                {
                    if (Apply({.kind = "addGameNumber", .value = "0", .typeName = typeName, .name = value}))
                        SetStatus(made);
                    return;
                }
                const auto failure = makeGameNumber_(value);
                SetStatus(failure.empty() ? made : QString::fromStdString(failure));
            });
            return;
        }
        QTimer::singleShot(0, this, [this, typeName, value, valueKind]
        { (void)Apply({.kind = "addVariable", .typeName = typeName, .name = value, .valueKind = valueKind}); });
    };
    QObject::connect(add, &QPushButton::clicked, this, submit);
    QObject::connect(name, &QLineEdit::returnPressed, this, submit);
    sectionLayout->addWidget(make, 0, Qt::AlignLeft);
    sectionLayout->addWidget(form, 0, Qt::AlignLeft);
    layout->addWidget(section);
}

void BehaviorBlocksCanvas::Rebuild()
{
    const int scroll = eventsScroll_->verticalScrollBar()->value();
    const int across = eventsScroll_->horizontalScrollBar()->value();
    // Nothing is painted until the new blocks are in place and the view is
    // back where it was, so a change never shows a half-built canvas.
    if (frozen_++ == 0) setUpdatesEnabled(false);
    ApplyChrome();
    BuildChips();
    BuildPalette();
    FillEventPicker();
    // The stacks are built at the canvas's zoom; the palette and the panels keep their size.
    const ZoomScope zoom(zoom_);
    // A stack that shows what it showed before is kept as it is; only the
    // stacks that changed are built again.
    std::map<QString, QWidget*> kept;
    while (auto* item = eventsLayout_->takeAt(0))
    {
        auto* widget = item->widget();
        if (auto* child = item->layout()) ClearLayout(child);
        delete item;
        if (!widget) continue;
        if (widget->property(kStackPrint).isValid())
        {
            kept[widget->objectName()] = widget;
            continue;
        }
        widget->hide();
        widget->setParent(nullptr);
        widget->deleteLater();
    }
    eventsLayout_->setContentsMargins(Z(22), Z(22), Z(22), Z(22));
    eventsLayout_->setSpacing(Z(18));
    const auto chrome = ChromeFor(theme_);
    // What every stack is drawn with besides its own blocks.
    std::string around = libraryPrint_;
    Print(around, static_cast<long long>(theme_));
    Print(around, static_cast<long long>(depth_));
    Print(around, static_cast<long long>(codePlacement_));
    Print(around, static_cast<long long>(std::lround(zoom_ * 1000)));
    Print(around, sideList_);
    Print(around, valuePanelEnabled_);
    Print(around, twoD_);
    Print(around, static_cast<bool>(stackLetGoOutside_));
    Print(around, static_cast<bool>(watch_));
    for (const auto& key : watched_) Print(around, key);
    Print(around, "|numbers");
    for (const auto& name : gameNumbers_) Print(around, name);
    const auto stack = [&](const QString& name, const std::string& print, const std::string& id,
                           const std::function<QWidget*()>& build)
    {
        QWidget* section = nullptr;
        const bool touched = std::any_of(touched_.begin(), touched_.end(), [&id](const std::string& edited)
        { return edited == id || edited.starts_with(id + "/"); });
        if (const auto found = kept.find(name); found != kept.end())
        {
            if (!touched && found->second->property(kStackPrint).toByteArray() == QByteArray::fromStdString(print))
                section = found->second;
            else
            {
                found->second->hide();
                found->second->setParent(nullptr);
                found->second->deleteLater();
            }
            kept.erase(found);
        }
        if (section)
        {
            // Where the creator left it, at the zoom it is drawn at.
            if (const auto place = positions_.find(id); place != positions_.end())
                section->setProperty(kFreePosition, QPoint(Z(place->second.x()), Z(place->second.y())));
            else section->setProperty(kFreePosition, QVariant());
        }
        else
        {
            section = build();
            section->setProperty(kStackPrint, QByteArray::fromStdString(print));
        }
        eventsLayout_->addWidget(section);
    };
    BuildObjectScripts();
    for (const auto& type : projection_.behaviors)
    {
        const bool words = !ShowsCode();
        auto* title = new QLabel(words ? ReadableName(type.type) : QString::fromStdString(type.type), events_);
        if (title->text() != QString::fromStdString(type.type))
            title->setToolTip(QStringLiteral("In C#: %1").arg(QString::fromStdString(type.type)));
        title->setFont(SansFont(18, 700));
        eventsLayout_->addWidget(title);
        BuildVariables(type, eventsLayout_);
        for (const auto& event : type.events)
        {
            auto print = around;
            Print(print, event);
            stack(QString::fromStdString("saga.blocks.event." + event.id), print, event.id,
                [&] { return BuildEvent(event); });
        }
        // A loose stack's menu lists the type's events to put it under.
        std::string events = around;
        for (const auto& event : type.events)
        {
            Print(events, event.id);
            Print(events, event.event);
            Print(events, event.label);
        }
        for (const auto& loose : type.loose)
        {
            auto print = events;
            Print(print, loose);
            stack(QString::fromStdString("saga.blocks.loose." + loose.id), print, loose.id,
                [&] { return BuildLoose(type, loose); });
        }
        if (!type.missingEvents.empty())
        {
            auto* add = new QToolButton(events_);
            add->setObjectName(QStringLiteral("SagaBlocksTextButton"));
            add->setProperty("action", QString::fromStdString("saga.blocks.add-event." + type.type));
            add->setAccessibleName(QStringLiteral("Add event"));
            add->setText(QStringLiteral("+ Add event"));
            add->setFont(SansFont(12, 500));
            add->setPopupMode(QToolButton::InstantPopup);
            add->setStyleSheet(QStringLiteral("QToolButton::menu-indicator { image: none; }"));
            auto* menu = new QMenu(add);
            for (const auto& missing : type.missingEvents)
            {
                auto* action = menu->addAction(EventLabel(missing));
                action->setObjectName(QString::fromStdString("saga.blocks.add-event." + type.type + "." + missing));
                QObject::connect(action, &QAction::triggered, this, [this, name = type.type, missing]
                {
                    QTimer::singleShot(0, this, [this, name, missing]
                    { (void)Apply({.kind = "addEvent", .typeName = name, .event = missing}); });
                });
            }
            add->setMenu(menu);
            eventsLayout_->addWidget(add);
        }
        auto* function = new QToolButton(events_);
        function->setObjectName(QStringLiteral("SagaBlocksTextButton"));
        function->setProperty("action", QString::fromStdString("saga.blocks.add-function." + type.type));
        function->setAccessibleName(QStringLiteral("Add function"));
        function->setText(QStringLiteral("+ Add function"));
        function->setFont(SansFont(12, 500));
        QObject::connect(function, &QToolButton::clicked, this, [this, function, name = type.type]
        {
            bool accepted = false;
            const auto text = QInputDialog::getText(function, QStringLiteral("Add function"),
                QStringLiteral("Name of the new function, such as AddScore:"), QLineEdit::Normal, {}, &accepted)
                                  .trimmed();
            if (!accepted || text.isEmpty()) return;
            QTimer::singleShot(0, this, [this, name, text]
            { (void)Apply({.kind = "addFunction", .typeName = name, .name = text.toStdString()}); });
        });
        eventsLayout_->addWidget(function);
    }
    // An object can have many scripts: each one is a C#
    // file of its own, so two "When the game starts" never get in each
    // other's way.
    if (newScript_)
    {
        auto* script = new QToolButton(events_);
        script->setObjectName(QStringLiteral("SagaBlocksTextButton"));
        script->setProperty("action", QStringLiteral("saga.blocks.new-script"));
        script->setAccessibleName(QStringLiteral("New script"));
        script->setText(QStringLiteral("+ New script"));
        script->setToolTip(QStringLiteral("Give this object another script. Each script is a C# file of its own."));
        script->setFont(SansFont(12, 500));
        QObject::connect(script, &QToolButton::clicked, this, [this]
        {
            // Making the script opens it, which draws this canvas again.
            QTimer::singleShot(0, this, [this]
            {
                if (!newScript_) return;
                const auto failure = newScript_();
                if (!failure.empty()) SetStatus(QString::fromStdString(failure));
            });
        });
        eventsLayout_->addWidget(script);
    }
    (void)chrome;
    for (auto& [name, section] : kept)
    {
        section->hide();
        section->setParent(nullptr);
        section->deleteLater();
    }
    touched_.clear();
    if (!selected_.empty() && !FindBehaviorBlock(projection_, selected_))
    {
        bool known = false;
        for (const auto& type : projection_.behaviors)
        {
            for (const auto& event : type.events) known |= event.id == selected_;
            for (const auto& stack : type.loose) known |= stack.id == selected_;
            for (const auto& variable : type.variables) known |= variable.id == selected_;
        }
        if (!known) selected_.clear();
    }
    hovered_.clear();
    ShowSelection();
    QTimer::singleShot(0, this, [this, scroll, across]
    {
        // While the wheel still turns the picture stands in front; the view
        // finds its point under the pointer once the wheel rests.
        const bool zooming = zoomPicture_ && zoomRest_->isActive();
        if (zoomAnchor_ && !zooming)
        {
            // After a zoom the point that was under the pointer comes back under it.
            const auto [content, at] = *zoomAnchor_;
            zoomAnchor_.reset();
            events_->adjustSize();
            eventsScroll_->horizontalScrollBar()->setValue(static_cast<int>(std::lround(content.x() * zoom_)) - at.x());
            eventsScroll_->verticalScrollBar()->setValue(static_cast<int>(std::lround(content.y() * zoom_)) - at.y());
        }
        else
        {
            eventsScroll_->verticalScrollBar()->setValue(scroll);
            eventsScroll_->horizontalScrollBar()->setValue(across);
        }
        // The picture shown while zooming gives way to the blocks at their new size.
        if (zoomPicture_ && !zoomRest_->isActive())
        {
            zoomPicture_->hide();
            zoomPicture_->deleteLater();
            zoomPicture_ = nullptr;
        }
        // Painted once, with the blocks in place and the view where it was.
        if (--frozen_ == 0) setUpdatesEnabled(true);
        // The value panel follows its number into the new blocks, or closes.
        if (valuePanel_ && valuePanel_->isVisible())
        {
            const bool editing = valuePanel_->findChild<QDoubleSpinBox*>()->hasFocus() ||
                valuePanel_->findChild<QSlider*>()->isSliderDown();
            if (!sideList_) HideValuePanel();
            else if (editing) PlaceValuePanel();
            else ShowValuePanel(valueOwner_, valueSlot_);
        }
    });
}

QWidget* BehaviorBlocksCanvas::BuildEvent(const BehaviorBlockEvent& event)
{
    const auto chrome = ChromeFor(theme_);
    auto* section = new QWidget(events_);
    section->setObjectName(QString::fromStdString("saga.blocks.event." + event.id));
    // Places are kept at the blocks' own size and drawn at the zoom.
    if (const auto place = positions_.find(event.id); place != positions_.end())
        section->setProperty(kFreePosition, QPoint(Z(place->second.x()), Z(place->second.y())));
    auto* layout = new QVBoxLayout(section);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(chrome.gap);
    const auto look = LookFor(theme_, kEvents, Part::Hat);
    auto* hat = new BlockFrame(section, look, chrome.accent, {}, [this, parent = event.id](const QMimeData& mime)
    { DropAt(parent, 0, mime.data(kTemplateMime), mime.data(kBlockMime)); });
    hat->setObjectName(QStringLiteral("SagaBlockHat"));
    hat->setProperty("blockId", QString::fromStdString(event.id));
    hat->setToolTip(QStringLiteral("Click, then click palette blocks to add them here. Double-click to see the C#."));
    auto* row = new QHBoxLayout(hat);
    row->setContentsMargins(look.padLeft, 0, look.padRight, look.notch ? 6 : 0);
    row->setSpacing(0);
    if (look.handle.isValid())
    {
        row->addWidget(new HandleDots(hat, look.handle));
        row->addSpacing(7);
    }
    const auto* picture = BlockIcons::ForEvent(event.event);
    AddMarker(row, hat, look, kEvents, picture, ShowsCode());
    AddIcon(row, hat, picture, PictureColor(look, picture, ShowsCode()));
    // Low depth names the C# method the stack is, such as OnUpdate.
    const auto& hatText = ShowsCode() && !event.event.empty() ? event.event : event.label;
    AddTokens(row, hat, {{ShowsCode() || event.kind == "function" ? "fn" : "w", hatText, -1}}, event.id, {}, kEvents, true, false);
    hat->clicked = [this, id = event.id] { Select(id); };
    hat->hovered = [this, hat](bool entered) { Hover(hat, entered); };
    // Dragging the hat moves the whole stack. Let go on an object outside
    // the canvas, it copies the stack there and goes back where it was.
    auto start = std::make_shared<std::optional<QPoint>>();
    std::string code;
    for (const auto& block : event.blocks)
        code += (code.empty() ? "" : "\n") + (block.text.empty() ? block.code : block.text);
    hat->EnableMoving(
        [this, section, start](QPoint delta)
        {
            if (!*start) *start = section->pos();
            const auto shift = [this, section](QPoint by)
            {
                const QPoint place(std::max(0, section->x() + by.x()), std::max(0, section->y() + by.y()));
                section->setProperty(kFreePosition, place);
                section->move(place);
                section->raise();
                // The canvas grows as the stack goes past its end, so there is always room further out.
                eventsLayout_->invalidate();
            };
            shift(delta);
            ScrollNearEdges(shift);
        },
        [this, section, start, id = event.id, method = event.event, code]
        {
            StopScrollingNearEdges();
            const auto from = std::exchange(*start, std::nullopt);
            const auto global = QCursor::pos();
            if (stackLetGoOutside_ && from && !method.empty() && !code.empty() &&
                !QRect(mapToGlobal(QPoint(0, 0)), size()).contains(global))
            {
                section->setProperty(kFreePosition, *from);
                section->move(*from);
                eventsLayout_->invalidate();
                const auto told = stackLetGoOutside_(global, method, code);
                if (!told.empty()) SetStatus(QString::fromStdString(told));
                return;
            }
            positions_[id] = QPoint(static_cast<int>(std::lround(section->x() / zoom_)),
                static_cast<int>(std::lround(section->y() / zoom_)));
            section->setProperty(kFreePosition, section->pos());
            eventsLayout_->invalidate();
            if (positionsChanged_) positionsChanged_(positions_);
        });
    hat->doubleClicked = [this, id = event.id] { if (lineActivated_) lineActivated_(LinesOf(id).first); };
    hat->setContextMenuPolicy(Qt::CustomContextMenu);
    QObject::connect(hat, &QWidget::customContextMenuRequested, hat,
        [this, hat, id = event.id,
            count = static_cast<int>(event.blocks.size())](const QPoint& point)
        {
            const auto line = LinesOf(id).first;
            Select(id);
            QMenu menu(hat);
            auto* paste = menu.addAction(QStringLiteral("Paste at the end"));
            paste->setEnabled(!QApplication::clipboard()->text().trimmed().isEmpty());
            auto* show = menu.addAction(QStringLiteral("Show in C#"));
            const auto* chosen = menu.exec(hat->mapToGlobal(point));
            if (chosen == paste) QTimer::singleShot(0, this, [this, id, count] { (void)PasteClipboard(id, count); });
            else if (chosen == show && lineActivated_) lineActivated_(line);
        });
    layout->addWidget(hat, 0, Qt::AlignLeft);
    for (const auto& block : event.blocks) layout->addWidget(BuildBlock(block), 0, Qt::AlignLeft);
    layout->addWidget(new DropZone(section, event.blocks.empty(), chrome.accent, chrome.muted,
        [this, parent = event.id, count = static_cast<int>(event.blocks.size())](const QMimeData& mime)
        { DropAt(parent, count, mime.data(kTemplateMime), mime.data(kBlockMime)); }), 0, Qt::AlignLeft);
    return section;
}

QWidget* BehaviorBlocksCanvas::BuildLoose(const BehaviorBlocksType& type, const BehaviorBlockEvent& stack)
{
    const auto chrome = ChromeFor(theme_);
    auto* section = new QWidget(events_);
    section->setObjectName(QString::fromStdString("saga.blocks.loose." + stack.id));
    section->setProperty("looseStack", QString::fromStdString(stack.id));
    if (const auto place = positions_.find(stack.id); place != positions_.end())
        section->setProperty(kFreePosition, QPoint(Z(place->second.x()), Z(place->second.y())));
    auto* layout = new QVBoxLayout(section);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(chrome.gap);

    // No hat: a quiet line over the blocks says why they do not run, and
    // holding it moves the stack, as an event's hat moves its stack.
    auto look = LookFor(theme_, kCode, Part::Middle);
    look.fill = Qt::transparent;
    look.border = QColor();
    look.radius = {};
    look.minHeight = Z(20);
    auto* handle = new BlockFrame(section, look, chrome.accent, {}, [this, parent = stack.id](const QMimeData& mime)
    { DropAt(parent, 0, mime.data(kTemplateMime), mime.data(kBlockMime)); });
    handle->setObjectName(QStringLiteral("SagaBlocksLooseHandle"));
    handle->setProperty("blockId", QString::fromStdString(stack.id));
    handle->setToolTip(QStringLiteral(
        "These blocks have no event on top, so they do not run. They wait in the C# file as // comment lines. "
        "Drag them onto an event to run them."));
    auto* row = new QHBoxLayout(handle);
    row->setContentsMargins(Z(2), 0, Z(8), 0);
    row->setSpacing(Z(6));
    row->addWidget(new HandleDots(handle, chrome.muted));
    auto* caption = new QLabel(QStringLiteral("Not run: no event on top"), handle);
    caption->setObjectName(QStringLiteral("SagaBlocksLooseCaption"));
    caption->setAttribute(Qt::WA_TransparentForMouseEvents);
    auto font = SansFont(11, 500);
    font.setItalic(true);
    caption->setFont(font);
    caption->setStyleSheet(QStringLiteral("color: %1;").arg(chrome.muted.name()));
    row->addWidget(caption);
    handle->clicked = [this, id = stack.id] { Select(id); };
    handle->doubleClicked = [this, id = stack.id] { if (lineActivated_) lineActivated_(LinesOf(id).first); };
    handle->EnableMoving(
        [this, section](QPoint delta)
        {
            const auto shift = [this, section](QPoint by)
            {
                const QPoint place(std::max(0, section->x() + by.x()), std::max(0, section->y() + by.y()));
                section->setProperty(kFreePosition, place);
                section->move(place);
                section->raise();
                eventsLayout_->invalidate();
            };
            shift(delta);
            ScrollNearEdges(shift);
        },
        [this, section, id = stack.id]
        {
            StopScrollingNearEdges();
            // Let go over an event: the blocks go under it and run.
            section->hide();
            const auto* under = QApplication::widgetAt(QCursor::pos());
            section->show();
            for (; under && under != events_; under = under->parentWidget())
                if (under->objectName().startsWith(QStringLiteral("saga.blocks.event.")))
                {
                    const auto eventId = under->objectName().mid(18).toStdString();
                    QTimer::singleShot(0, this, [this, id, eventId] { (void)AttachLoose(id, eventId); });
                    return;
                }
            positions_[id] = QPoint(static_cast<int>(std::lround(section->x() / zoom_)),
                static_cast<int>(std::lround(section->y() / zoom_)));
            section->setProperty(kFreePosition, section->pos());
            eventsLayout_->invalidate();
            if (positionsChanged_) positionsChanged_(positions_);
        });
    handle->setContextMenuPolicy(Qt::CustomContextMenu);
    QObject::connect(handle, &QWidget::customContextMenuRequested, handle,
        [this, handle, id = stack.id, events = type.events](const QPoint& point)
        {
            const auto line = LinesOf(id).first;
            Select(id);
            QMenu menu(handle);
            auto* under = menu.addMenu(QStringLiteral("Put under"));
            under->setObjectName(QStringLiteral("saga.blocks.loose.put-under"));
            std::map<QAction*, std::string> targets;
            for (const auto& event : events)
                targets[under->addAction(ShowsCode() ? QString::fromStdString(event.event) : QString::fromStdString(event.label))] =
                    event.id;
            under->setEnabled(!targets.empty());
            auto* show = menu.addAction(QStringLiteral("Show in C#"));
            menu.addSeparator();
            auto* remove = menu.addAction(QStringLiteral("Delete these blocks"));
            const auto* chosen = menu.exec(handle->mapToGlobal(point));
            if (chosen == show && lineActivated_) lineActivated_(line);
            else if (chosen == remove)
                QTimer::singleShot(0, this, [this, id] { (void)Apply({.kind = "delete", .blockId = id}); });
            else
                for (const auto& [action, eventId] : targets)
                    if (action == chosen)
                        QTimer::singleShot(0, this, [this, id, eventId = eventId] { (void)AttachLoose(id, eventId); });
        });
    layout->addWidget(handle, 0, Qt::AlignLeft);

    looseBuilding_ = true;
    for (const auto& block : stack.blocks) layout->addWidget(BuildBlock(block), 0, Qt::AlignLeft);
    looseBuilding_ = false;
    layout->addWidget(new DropZone(section, stack.blocks.empty(), chrome.accent, chrome.muted,
        [this, parent = stack.id, count = static_cast<int>(stack.blocks.size())](const QMimeData& mime)
        { DropAt(parent, count, mime.data(kTemplateMime), mime.data(kBlockMime)); }), 0, Qt::AlignLeft);
    // The blocks look as they will once they run, a little faded.
    auto* fade = new QGraphicsOpacityEffect(section);
    fade->setOpacity(0.72);
    section->setGraphicsEffect(fade);
    return section;
}

bool BehaviorBlocksCanvas::AttachLoose(const std::string& stackId, const std::string& eventId)
{
    for (const auto& type : projection_.behaviors)
        for (const auto& event : type.events)
            if (event.id == eventId)
                return Apply({.kind = "move", .blockId = stackId, .parentId = eventId,
                    .index = static_cast<int>(event.blocks.size())});
    return false;
}

void BehaviorBlocksCanvas::DropEvent(const std::string& typeName, const std::string& event, QPoint at)
{
    // The new event's stack starts where its hat was let go.
    positions_[typeName + "/" + event] = QPoint(static_cast<int>(std::lround(std::max(0, at.x()) / zoom_)),
        static_cast<int>(std::lround(std::max(0, at.y()) / zoom_)));
    if (positionsChanged_) positionsChanged_(positions_);
    (void)Apply({.kind = "addEvent", .typeName = typeName, .event = event});
}

void BehaviorBlocksCanvas::DropLoose(const QMimeData& mime, QPoint at)
{
    if (projection_.behaviors.empty()) return;
    // The block lands where its picture was let go, not at the pointer.
    at -= ReadPoint(mime, kHoldMime);
    if (mime.hasFormat(QString::fromLatin1(kEventMime)))
    {
        const auto parts = QString::fromUtf8(mime.data(QString::fromLatin1(kEventMime))).split(QLatin1Char('\n'));
        if (parts.size() == 2) DropEvent(parts[0].toStdString(), parts[1].toStdString(), at);
        return;
    }
    const auto blockId = mime.data(kBlockMime).toStdString();
    // A block keeps to its own behavior; a palette block goes to the first one.
    const auto typeName = blockId.empty() ? projection_.behaviors.front().type : blockId.substr(0, blockId.find('/'));
    const auto* type = &projection_.behaviors.front();
    for (const auto& item : projection_.behaviors)
        if (item.type == typeName) type = &item;
    // A loose stack let go on the empty canvas only moves there.
    if (blockId.find("/@loose/") != std::string::npos && std::count(blockId.begin(), blockId.end(), '/') == 2) return;
    int number = 0;
    for (const auto& stack : type->loose)
        number = std::max(number, std::atoi(stack.id.substr(stack.id.rfind('/') + 1).c_str()));
    // The new stack is drawn where the block was let go.
    positions_[type->type + "/@loose/" + std::to_string(number + 1)] =
        QPoint(static_cast<int>(std::lround(std::max(0, at.x()) / zoom_)),
            static_cast<int>(std::lround(std::max(0, at.y()) / zoom_)));
    if (positionsChanged_) positionsChanged_(positions_);
    DropAt(type->type + "/@loose/+", 0, mime.data(kTemplateMime), mime.data(kBlockMime));
}

QWidget* BehaviorBlocksCanvas::BuildBlock(const BehaviorBlock& block)
{
    // A block of a loose stack shows its values but is changed once it is under an event.
    const bool loose = looseBuilding_;
    const auto chrome = ChromeFor(theme_);
    const int category = CategoryOf(block.category);
    auto* holder = new QWidget(events_);
    auto* holderLayout = new QVBoxLayout(holder);
    holderLayout->setContentsMargins(0, 0, 0, 0);
    holderLayout->setSpacing(0);

    const auto parent = ParentOf(block.id);
    const auto index = IndexOf(block.id);
    const bool container = block.container && !block.bodies.empty();
    const auto look = LookFor(theme_, category, container ? Part::Container : Part::Block);
    const auto firstBody = container ? block.bodies.front().id : std::string{};
    if (!block.note.empty())
    {
        // The // lines above the statement, shown as a note on the block.
        auto* note = new QLabel(QString::fromStdString(block.note), holder);
        note->setObjectName(QStringLiteral("SagaBlockNote"));
        note->setProperty("noteFor", QString::fromStdString(block.id));
        note->setTextFormat(Qt::PlainText);
        note->setWordWrap(true);
        note->setMaximumWidth(Z(460));
        auto font = SansFont(12, 400);
        font.setItalic(true);
        note->setFont(font);
        note->setStyleSheet(
            QStringLiteral("color: %1; border-left: 2px solid %2; padding: 1px 8px; margin-bottom: 3px;")
                .arg(chrome.muted.name(), CategoryColor(theme_, category).name()));
        note->setToolTip(QStringLiteral(
            "A note: the // lines above this block in C#. Right-click the block to change it."));
        holderLayout->addWidget(note, 0, Qt::AlignLeft);
    }
    auto* frame = new BlockFrame(holder, look, chrome.accent, QString::fromStdString(block.id),
        [this, parent, index, firstBody](const QMimeData& mime)
        {
            // Dropped on a container: at the top of its first body. Otherwise: before this block.
            if (!firstBody.empty()) DropAt(firstBody, 0, mime.data(kTemplateMime), mime.data(kBlockMime));
            else DropAt(parent, index, mime.data(kTemplateMime), mime.data(kBlockMime));
        });
    frame->setObjectName(QStringLiteral("SagaBlock"));
    frame->setProperty("blockId", QString::fromStdString(block.id));
    frame->setToolTip(QString::fromStdString(block.code).section(QLatin1Char('\n'), 0, 0));
    auto* row = new QHBoxLayout(frame);
    row->setContentsMargins(look.padLeft, 0, look.padRight, look.notch ? 6 : 0);
    row->setSpacing(0);
    if (look.handle.isValid())
    {
        row->addWidget(new HandleDots(frame, look.handle));
        row->addSpacing(7);
    }
    const auto* picture = BlockIcons::ForBlock(block.templateId, BlockIcons::FirstChoice(block.words));
    AddMarker(row, frame, look, category, picture, ShowsCode());
    AddIcon(row, frame, picture, PictureColor(look, picture, ShowsCode()));
    AddTokens(row, frame, ShowsCode() ? block.tokens : block.words, block.id, block.inputs,
        category, false, !loose);
    frame->clicked = [this, id = block.id] { Select(id); };
    frame->hovered = [this, frame](bool entered) { Hover(frame, entered); };
    frame->doubleClicked = [this, id = block.id] { if (lineActivated_) lineActivated_(LinesOf(id).first); };
    frame->setContextMenuPolicy(Qt::CustomContextMenu);
    QObject::connect(frame, &QWidget::customContextMenuRequested, frame,
        [this, frame, id = block.id, parent, index, container, note = block.note, loose,
            declared = block.templateId == "variable.let" ? DeclaredName(block) : std::string{}](const QPoint& point)
        {
            const auto line = LinesOf(id).first;
            Select(id);
            QMenu menu(frame);
            if (loose)
            {
                // It does not run: it can be copied, seen in C# or thrown away.
                auto* copy = menu.addAction(QStringLiteral("Copy"));
                auto* show = menu.addAction(QStringLiteral("Show in C#"));
                menu.addSeparator();
                auto* remove = menu.addAction(QStringLiteral("Delete"));
                const auto* chosen = menu.exec(frame->mapToGlobal(point));
                if (chosen == copy) CopyBlock(id);
                else if (chosen == show && lineActivated_) lineActivated_(line);
                else if (chosen == remove)
                    QTimer::singleShot(0, this, [this, id] { (void)Apply({.kind = "delete", .blockId = id}); });
                return;
            }
            auto* up = menu.addAction(QStringLiteral("Move up"));
            up->setEnabled(index > 0);
            auto* down = menu.addAction(QStringLiteral("Move down"));
            auto* duplicate = menu.addAction(QStringLiteral("Duplicate"));
            auto* copy = menu.addAction(QStringLiteral("Copy"));
            auto* paste = menu.addAction(QStringLiteral("Paste after"));
            paste->setEnabled(!QApplication::clipboard()->text().trimmed().isEmpty());
            auto* show = menu.addAction(QStringLiteral("Show in C#"));
            menu.addSeparator();
            auto* editNote =
                menu.addAction(note.empty() ? QStringLiteral("Add note...") : QStringLiteral("Edit note..."));
            QAction* removeNote = note.empty() ? nullptr : menu.addAction(QStringLiteral("Remove note"));
            menu.addSeparator();
            auto* wrapIf = menu.addAction(QStringLiteral("Put inside if"));
            auto* wrapRepeat = menu.addAction(QStringLiteral("Put inside repeat"));
            auto* unwrap = menu.addAction(QStringLiteral("Take blocks out"));
            unwrap->setEnabled(container);
            auto* extract = menu.addAction(QStringLiteral("Move into a function..."));
            QAction* rename = nullptr;
            if (!declared.empty()) rename = menu.addAction(QStringLiteral("Rename variable..."));
            menu.addSeparator();
            auto* remove = menu.addAction(QStringLiteral("Delete"));
            const auto* chosen = menu.exec(frame->mapToGlobal(point));
            std::optional<BehaviorBlockOperation> operation;
            if (chosen == up) operation = BehaviorBlockOperation{.kind = "move", .blockId = id, .parentId = parent, .index = index - 1};
            else if (chosen == down) operation = BehaviorBlockOperation{.kind = "move", .blockId = id, .parentId = parent, .index = index + 1};
            else if (chosen == duplicate) operation = BehaviorBlockOperation{.kind = "duplicate", .blockId = id};
            else if (chosen == wrapIf) operation = BehaviorBlockOperation{.kind = "wrap", .blockId = id, .templateId = "control.if"};
            else if (chosen == wrapRepeat)
                operation = BehaviorBlockOperation{.kind = "wrap", .blockId = id, .templateId = "control.repeat"};
            else if (chosen == unwrap) operation = BehaviorBlockOperation{.kind = "unwrap", .blockId = id};
            else if (chosen == remove) operation = BehaviorBlockOperation{.kind = "delete", .blockId = id};
            else if (rename != nullptr && chosen == rename) RenameBlock(id, declared);
            else if (chosen == extract) ExtractBlock(id);
            else if (chosen == show && lineActivated_) lineActivated_(line);
            else if (chosen == copy) CopyBlock(id);
            else if (chosen == paste)
                QTimer::singleShot(0, this, [this, parent, index] { (void)PasteClipboard(parent, index + 1); });
            else if (chosen == editNote) EditNote(id, note);
            else if (removeNote != nullptr && chosen == removeNote)
                operation = BehaviorBlockOperation{.kind = "setNote", .blockId = id};
            if (operation) QTimer::singleShot(0, this, [this, operation = *operation] { (void)Apply(operation); });
        });
    holderLayout->addWidget(frame, 0, Qt::AlignLeft);
    if (!container) return holder;

    for (std::size_t bodyIndex = 0; bodyIndex < block.bodies.size(); ++bodyIndex)
    {
        const auto& body = block.bodies[bodyIndex];
        if (bodyIndex > 0)
        {
            const auto middleLook = LookFor(theme_, category, Part::Middle);
            auto* middle = new BlockFrame(holder, middleLook, chrome.accent, {},
                [this, id = body.id](const QMimeData& mime)
                { DropAt(id, 0, mime.data(kTemplateMime), mime.data(kBlockMime)); });
            middle->setObjectName(QStringLiteral("SagaBlockMiddle"));
            middle->setProperty("blockId", QString::fromStdString(body.id));
            auto* middleRow = new QHBoxLayout(middle);
            middleRow->setContentsMargins(middleLook.padLeft, 0, middleLook.padRight, middleLook.notch ? 6 : 0);
            middleRow->setSpacing(0);
            AddTokens(middleRow, middle, {{"kw", body.label.empty() ? std::string("otherwise") : body.label, -1}}, body.id, {},
                category, false, false);
            middle->clicked = [this, id = body.id] { Select(id); };
            holderLayout->addWidget(middle, 0, Qt::AlignLeft);
        }
        holderLayout->addWidget(BuildBody(block, body, holder), 0, Qt::AlignLeft);
    }
    auto* foot = new StripWidget(holder, FootFor(theme_, category));
    foot->setFixedSize(Z(150), Z(14));
    holderLayout->addWidget(foot, 0, Qt::AlignLeft);
    return holder;
}

QWidget* BehaviorBlocksCanvas::BuildBody(const BehaviorBlock& block, const BehaviorBlockBody& body, QWidget* parent)
{
    const auto chrome = ChromeFor(theme_);
    const int category = CategoryOf(block.category);
    auto* row = new QWidget(parent);
    row->setObjectName(QString::fromStdString("saga.blocks.body." + body.id));
    auto* rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(0, 0, 0, 0);
    rowLayout->setSpacing(0);
    auto* arm = new StripWidget(row, ArmFor(theme_, category));
    arm->setFixedWidth(Z(16));
    arm->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Minimum);
    rowLayout->addWidget(arm);
    auto* inner = new QWidget(row);
    auto* innerLayout = new QVBoxLayout(inner);
    innerLayout->setContentsMargins(chrome.inner);
    innerLayout->setSpacing(chrome.gap);
    for (const auto& child : body.blocks) innerLayout->addWidget(BuildBlock(child), 0, Qt::AlignLeft);
    innerLayout->addWidget(new DropZone(inner, body.blocks.empty(), chrome.accent, chrome.muted,
        [this, id = body.id, count = static_cast<int>(body.blocks.size())](const QMimeData& mime)
        { DropAt(id, count, mime.data(kTemplateMime), mime.data(kBlockMime)); }), 0, Qt::AlignLeft);
    rowLayout->addWidget(inner, 0, Qt::AlignLeft | Qt::AlignTop);
    return row;
}

void BehaviorBlocksCanvas::ShowSelection()
{
    for (auto* frame : findChildren<QFrame*>())
    {
        const auto id = frame->property("blockId");
        if (!id.isValid()) continue;
        const bool selected = !selected_.empty() && id.toString().toStdString() == selected_;
        if (frame->property("sagaSelected").toBool() == selected) continue;
        frame->setProperty("sagaSelected", selected);
        frame->update();
    }
    FollowEventPicker();
    ShowCodeLines();
    const auto first = LinesOf(selected_).first;
    if (first > 0 && static_cast<int>(first) <= code_->blockCount() && !code_->hasFocus())
    {
        movingCodeCursor_ = true;
        code_->setTextCursor(QTextCursor(code_->document()->findBlockByNumber(static_cast<int>(first) - 1)));
        code_->centerCursor();
        code_->horizontalScrollBar()->setValue(0);
        movingCodeCursor_ = false;
    }
}

std::pair<std::uint32_t, std::uint32_t> BehaviorBlocksCanvas::LinesOf(const std::string& id) const
{
    if (id.empty()) return {0, 0};
    if (const auto* block = FindBehaviorBlock(projection_, id))
        return {block->startLine, std::max(block->startLine, block->endLine)};
    for (const auto& type : projection_.behaviors)
    {
        for (const auto& event : type.events)
            if (event.id == id) return {event.startLine, event.startLine};
        for (const auto& variable : type.variables)
            if (variable.id == id) return {variable.startLine, std::max(variable.startLine, variable.endLine)};
        // A loose stack: its marking line down to its last block's line.
        for (const auto& stack : type.loose)
            if (stack.id == id)
                return {stack.startLine,
                    stack.blocks.empty() ? stack.startLine : std::max(stack.startLine, stack.blocks.back().endLine)};
    }
    return {0, 0};
}

void BehaviorBlocksCanvas::ShowCodeLines()
{
    const auto chrome = ChromeFor(theme_);
    QList<QTextEdit::ExtraSelection> selections;
    const auto mark = [&](std::pair<std::uint32_t, std::uint32_t> lines, int alpha)
    {
        if (lines.first == 0) return;
        auto color = chrome.accent;
        color.setAlpha(alpha);
        for (auto line = lines.first; line <= lines.second && static_cast<int>(line) <= code_->blockCount(); ++line)
        {
            QTextEdit::ExtraSelection selection;
            selection.cursor = QTextCursor(code_->document()->findBlockByNumber(static_cast<int>(line) - 1));
            selection.format.setBackground(color);
            selection.format.setProperty(QTextFormat::FullWidthSelection, true);
            selections.push_back(selection);
        }
    };
    const auto chosen = LinesOf(selected_);
    const auto pointed = hovered_ == selected_ ? std::pair<std::uint32_t, std::uint32_t>{0, 0} : LinesOf(hovered_);
    // The pointed-at block is a lighter preview; the chosen one is plain to see.
    mark(pointed, chrome.dark ? 50 : 34);
    mark(chosen, chrome.dark ? 110 : 78);
    // The value being typed in a block is boxed in its line, so its source is plain.
    if (const auto span = ChosenValueSpan())
    {
        QTextEdit::ExtraSelection selection;
        selection.cursor = QTextCursor(code_->document());
        selection.cursor.setPosition(span->first);
        selection.cursor.setPosition(span->first + span->second, QTextCursor::KeepAnchor);
        selection.format.setBackground(chrome.accent);
        selection.format.setForeground(QColor(Qt::white));
        selections.push_back(selection);
    }
    code_->setExtraSelections(selections);

    if (chosen.first == 0 || static_cast<int>(chosen.first) > code_->blockCount())
    {
        footerNote_->clear();
        footerNote_->setVisible(false);
        return;
    }
    footerNote_->setText(chosen.first == chosen.second
        ? QStringLiteral("Line %1 comes from this block").arg(chosen.first)
        : QStringLiteral("Lines %1 to %2 come from this block").arg(chosen.first).arg(chosen.second));
    footerNote_->setToolTip(footerNote_->text());
    footerNote_->setVisible(true);
}

QString BehaviorBlocksCanvas::ChosenPlace() const
{
    const auto lines = LinesOf(selected_);
    if (selected_.empty() || lines.first == 0) return {};
    QString where;
    for (const auto& type : projection_.behaviors)
    {
        for (const auto& event : type.events)
            if (selected_ == event.id || selected_.rfind(event.id + "/", 0) == 0)
                where = QString::fromStdString(event.event.empty() ? event.label : event.event);
        for (const auto& variable : type.variables)
            if (selected_ == variable.id) where = QString::fromStdString(variable.name);
    }
    QStringList parts;
    if (!sourceName_.isEmpty()) parts << sourceName_;
    if (!where.isEmpty()) parts << where;
    parts << QStringLiteral("Line %1").arg(lines.first);
    return parts.join(QStringLiteral(" / "));
}

std::optional<std::pair<int, int>> BehaviorBlocksCanvas::ChosenValueSpan() const
{
    if (codeSlotOwner_.empty() || codeSlotIndex_ < 0) return std::nullopt;
    // The value as the projection has it, and which of the block's equal values it is.
    const std::vector<BehaviorBlockSlot>* inputs = nullptr;
    std::uint32_t first = 0;
    std::uint32_t last = 0;
    if (const auto* block = FindBehaviorBlock(projection_, codeSlotOwner_))
    {
        inputs = &block->inputs;
        first = block->startLine;
        // A container's own values are on its first line, not in its body.
        last = block->container ? block->startLine : std::max(block->startLine, block->endLine);
    }
    for (const auto& type : projection_.behaviors)
        for (const auto& variable : type.variables)
            if (variable.id == codeSlotOwner_)
            {
                inputs = &variable.inputs;
                first = variable.startLine;
                last = std::max(variable.startLine, variable.endLine);
            }
    if (!inputs || codeSlotIndex_ >= static_cast<int>(inputs->size()) || first == 0) return std::nullopt;
    const auto value = QString::fromStdString((*inputs)[static_cast<std::size_t>(codeSlotIndex_)].value).trimmed();
    if (value.isEmpty()) return std::nullopt;
    int ordinal = 0;
    int equal = 0;
    for (int index = 0; index < static_cast<int>(inputs->size()); ++index)
        if (QString::fromStdString((*inputs)[static_cast<std::size_t>(index)].value).trimmed() == value)
        {
            if (index < codeSlotIndex_) ++ordinal;
            ++equal;
        }
    // Every place the value stands alone in the block's lines.
    const auto alone = [](QChar c) { return !(c.isLetterOrNumber() || c == QLatin1Char('_') || c == QLatin1Char('.')); };
    std::vector<int> found;
    for (auto line = first; line <= last && static_cast<int>(line) <= code_->blockCount(); ++line)
    {
        const auto block = code_->document()->findBlockByNumber(static_cast<int>(line) - 1);
        const auto text = block.text();
        for (int at = text.indexOf(value); at >= 0; at = text.indexOf(value, at + 1))
        {
            const bool startsAlone = at == 0 || alone(text[at - 1]);
            const int end = at + static_cast<int>(value.size());
            const bool endsAlone = end >= text.size() || alone(text[end]);
            if (startsAlone && endsAlone) found.push_back(block.position() + at);
        }
    }
    // Only a safe match is shown: as many places in the code as the block has equal values.
    if (static_cast<int>(found.size()) != equal) return std::nullopt;
    return std::pair<int, int>{found[static_cast<std::size_t>(ordinal)], static_cast<int>(value.size())};
}

void BehaviorBlocksCanvas::SelectAtLine(int line)
{
    for (const auto& type : projection_.behaviors)
    {
        for (const auto& variable : type.variables)
            if (line >= static_cast<int>(variable.startLine) && line <= static_cast<int>(variable.endLine))
                return Select(variable.id);
        for (const auto& event : type.events)
            if (const auto* block = BlockAtLine(event.blocks, line)) return Select(block->id);
        for (const auto& event : type.events)
            if (line == static_cast<int>(event.startLine)) return Select(event.id);
    }
}

namespace
{
/// "openingDistance" or "opening_distance" reads as "Opening distance".
QString Humanize(const std::string& name)
{
    QString out;
    for (std::size_t at = 0; at < name.size(); ++at)
    {
        const QChar letter = QChar::fromLatin1(name[at]);
        if (letter == QLatin1Char('_')) { if (!out.endsWith(QLatin1Char(' '))) out += QLatin1Char(' '); continue; }
        if (at > 0 && letter.isUpper() && !out.endsWith(QLatin1Char(' '))) out += QLatin1Char(' ');
        out += out.isEmpty() ? letter.toUpper() : letter.toLower();
    }
    return out.trimmed();
}

constexpr double kPi = 3.14159265358979323846;

const QString& DegreeSign()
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

Measure MeasureOfName(QString name)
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
Measure SlotMeasure(const BehaviorBlocksProjection& projection, const std::string& ownerId, int slot)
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

/// The top of a slider: a round number about twice the value, at least `least`.
double RoundAbove(double value, double least)
{
    const double wanted = std::max(least, std::abs(value) * 2.0);
    const double power = std::pow(10.0, std::floor(std::log10(wanted)));
    for (const double step : {1.0, 2.0, 5.0, 10.0})
        if (step * power >= wanted) return step * power;
    return 10.0 * power;
}

QString WithUnit(double value, int decimals, const QString& unit)
{
    const auto number = QString::number(value, 'f', decimals);
    if (unit.isEmpty()) return number;
    return unit == DegreeSign() || unit == QLatin1String("%") ? number + unit : number + QLatin1Char(' ') + unit;
}

/// Where a turn ends, as a direction dial: drawn from above in 3D and on the
/// screen in 2D. 0 points up the dial; a positive angle turns to the left,
/// as the engine turns around its up axis. Drag the hand to set it; the
/// hand snaps to 15 degrees unless Shift is held.
class AngleDial final : public QWidget
{
public:
    AngleDial(QWidget* parent, QColor accent, QColor grid, QColor ink)
        : QWidget(parent), accent_(std::move(accent)), grid_(std::move(grid)), ink_(std::move(ink))
    {
        setObjectName(QStringLiteral("SagaBlocksValueDial"));
        setFixedSize(176, 176);
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::StrongFocus);
        setAccessibleName(QStringLiteral("Angle dial"));
    }

    void SetAngle(double degrees)
    {
        angle_ = degrees;
        update();
    }
    [[nodiscard]] double Angle() const noexcept { return angle_; }
    std::function<void(double)> changed;
    std::function<void(double)> released;

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QPointF center(width() / 2.0, height() / 2.0);
        const double radius = width() / 2.0 - 18;
        painter.setPen(QPen(grid_, 1));
        for (int line = 8; line < width(); line += 20)
        {
            painter.drawLine(QPointF(line, 0), QPointF(line, height()));
            painter.drawLine(QPointF(0, line), QPointF(width(), line));
        }
        painter.setPen(QPen(grid_.darker(130), 1, Qt::DashLine));
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(center, radius, radius);
        // Where the object faces now, then where the turn takes it.
        const auto direction = [&center](double degrees, double length)
        {
            const double turn = degrees * kPi / 180.0;
            return center + QPointF(-std::sin(turn) * length, -std::cos(turn) * length);
        };
        const auto arrowHead = [&painter](QPointF tip, QPointF from, const QColor& color)
        {
            const QPointF along = tip - from;
            const double length = std::hypot(along.x(), along.y());
            if (length < 1) return;
            const QPointF unit = along / length;
            const QPointF side(-unit.y(), unit.x());
            QPolygonF head;
            head << tip << tip - unit * 9 + side * 5 << tip - unit * 9 - side * 5;
            painter.setPen(Qt::NoPen);
            painter.setBrush(color);
            painter.drawPolygon(head);
        };
        painter.setPen(QPen(ink_.lighter(160), 2));
        painter.drawLine(center, direction(0, radius - 6));
        arrowHead(direction(0, radius - 2), center, ink_.lighter(160));
        const double sweep = std::fmod(angle_, 360.0);
        if (std::abs(sweep) > 0.5)
        {
            painter.setPen(QPen(accent_, 2));
            painter.setBrush(Qt::NoBrush);
            const double arc = radius * 0.62;
            painter.drawArc(QRectF(center.x() - arc, center.y() - arc, arc * 2, arc * 2), 90 * 16,
                            static_cast<int>(std::lround(sweep * 16)));
            const QPointF end = direction(sweep, arc);
            const QPointF before = direction(sweep - (sweep > 0 ? 8 : -8), arc);
            arrowHead(end, before, accent_);
        }
        painter.setPen(QPen(accent_, 2.5));
        painter.drawLine(center, direction(angle_, radius - 6));
        arrowHead(direction(angle_, radius - 1), center, accent_);
        // The object: a square with a mark on the side it faces.
        painter.save();
        painter.translate(center);
        painter.rotate(-angle_);
        painter.setPen(QPen(accent_, 1.5));
        painter.setBrush(palette().color(QPalette::Base));
        painter.drawRect(QRectF(-11, -11, 22, 22));
        painter.fillRect(QRectF(-6, -11, 12, 3), accent_);
        painter.restore();
    }

    void mousePressEvent(QMouseEvent* event) override { Track(event); }
    void mouseMoveEvent(QMouseEvent* event) override
    {
        if (event->buttons() & Qt::LeftButton) Track(event);
    }
    void mouseReleaseEvent(QMouseEvent*) override
    {
        if (released) released(angle_);
    }
    void keyPressEvent(QKeyEvent* event) override
    {
        const double step = event->modifiers() & Qt::ShiftModifier ? 1.0 : 15.0;
        if (event->key() == Qt::Key_Left || event->key() == Qt::Key_Up) Step(step);
        else if (event->key() == Qt::Key_Right || event->key() == Qt::Key_Down) Step(-step);
        else QWidget::keyPressEvent(event);
    }

private:
    void Track(QMouseEvent* event)
    {
        const QPointF from = event->position() - QPointF(width() / 2.0, height() / 2.0);
        if (std::hypot(from.x(), from.y()) < 4) return;
        double degrees = std::atan2(-from.x(), -from.y()) * 180.0 / kPi;
        if (!(event->modifiers() & Qt::ShiftModifier)) degrees = std::round(degrees / 15.0) * 15.0;
        if (degrees <= -180.0) degrees += 360.0;
        if (degrees == angle_) return;
        SetAngle(degrees);
        if (changed) changed(degrees);
    }
    void Step(double by)
    {
        double degrees = angle_ + by;
        if (degrees > 180.0) degrees -= 360.0;
        if (degrees <= -180.0) degrees += 360.0;
        SetAngle(degrees);
        if (changed) changed(degrees);
        if (released) released(degrees);
    }

    QColor accent_;
    QColor grid_;
    QColor ink_;
    double angle_ = 0;
};
bool HasMeasure(const BehaviorBlocksProjection& projection, const std::string& ownerId, int slot)
{
    return SlotMeasure(projection, ownerId, slot).kind != Measure::None;
}
} // namespace

void BehaviorBlocksCanvas::ScrollNearEdges(std::function<void(QPoint)> follow)
{
    edgeFollow_ = std::move(follow);
    if (!edgeScroll_)
    {
        edgeScroll_ = new QTimer(this);
        edgeScroll_->setInterval(16);
        QObject::connect(edgeScroll_, &QTimer::timeout, this, [this]
        {
            const auto went = ScrollBy(*eventsScroll_, EdgeStep(*eventsScroll_, QCursor::pos()));
            // The stack in the hand goes along, so it stays under the pointer.
            if (!went.isNull() && edgeFollow_) edgeFollow_(went);
        });
    }
    if (!edgeScroll_->isActive()) edgeScroll_->start();
}

void BehaviorBlocksCanvas::StopScrollingNearEdges()
{
    if (edgeScroll_) edgeScroll_->stop();
    edgeFollow_ = {};
}

void BehaviorBlocksCanvas::SetValuePanelEnabled(bool enabled)
{
    valuePanelEnabled_ = enabled;
    if (!enabled) HideValuePanel();
}

void BehaviorBlocksCanvas::SetSceneTwoDimensional(bool twoDimensional)
{
    if (twoD_ == twoDimensional) return;
    twoD_ = twoDimensional;
    if (valuePanel_ && valuePanel_->isVisible()) ShowValuePanel(valueOwner_, valueSlot_);
}

void BehaviorBlocksCanvas::SetZoom(double zoom)
{
    const auto* viewport = eventsScroll_->viewport();
    ZoomAt(zoom, QPoint(viewport->width() / 2, viewport->height() / 2));
}

void BehaviorBlocksCanvas::ZoomPreview(double zoom, QPoint at)
{
    zoom = std::clamp(std::round(zoom * 10.0) / 10.0, kZoomSmallest, kZoomLargest);
    if (std::abs(zoom - zoom_) < 0.001) return;
    if (!zoomRest_)
    {
        zoomRest_ = new QTimer(this);
        zoomRest_->setSingleShot(true);
        zoomRest_->setInterval(140);
        QObject::connect(zoomRest_, &QTimer::timeout, this, [this] { SettleZoom(); });
    }
    if (!zoomPicture_)
    {
        // The point of the canvas under the pointer, at the size the picture is taken at.
        auto* view = eventsScroll_->viewport();
        zoomAnchor_ = std::make_pair(QPointF((eventsScroll_->horizontalScrollBar()->value() + at.x()) / zoom_,
            (eventsScroll_->verticalScrollBar()->value() + at.y()) / zoom_), at);
        pictureZoom_ = zoom_;
        HideValuePanel();
        zoomPicture_ = new ZoomPicture(view, view->grab(), static_cast<DotCanvas*>(events_)->Fill(), at);
        zoomBar_->raise();
    }
    zoom_ = zoom;
    zoomLabel_->setText(QStringLiteral("%1%").arg(static_cast<int>(std::lround(zoom_ * 100))));
    static_cast<ZoomPicture*>(zoomPicture_)->SetScale(zoom_ / pictureZoom_);
    zoomRest_->start();
}

void BehaviorBlocksCanvas::SettleZoom()
{
    if (!zoomPicture_) return;
    if (zoomRest_) zoomRest_->stop();
    // Back where the wheel started: nothing to build, the picture just goes.
    if (std::abs(zoom_ - pictureZoom_) < 0.001)
    {
        zoomAnchor_.reset();
        zoomPicture_->hide();
        zoomPicture_->deleteLater();
        zoomPicture_ = nullptr;
        return;
    }
    Rebuild();
}

void BehaviorBlocksCanvas::ZoomAt(double zoom, QPoint at)
{
    // A wheel zoom still settling is finished first, from where it went.
    if (zoomPicture_) SettleZoom();
    zoom = std::clamp(std::round(zoom * 10.0) / 10.0, kZoomSmallest, kZoomLargest);
    if (std::abs(zoom - zoom_) < 0.001) return;
    // The point of the canvas under the pointer stays under it.
    const QPointF content((eventsScroll_->horizontalScrollBar()->value() + at.x()) / zoom_,
        (eventsScroll_->verticalScrollBar()->value() + at.y()) / zoom_);
    zoom_ = zoom;
    zoomAnchor_ = std::make_pair(content, at);
    zoomLabel_->setText(QStringLiteral("%1%").arg(static_cast<int>(std::lround(zoom_ * 100))));
    Rebuild();
}

void BehaviorBlocksCanvas::PlaceZoomBar()
{
    if (!zoomBar_) return;
    const auto area = eventsScroll_->viewport()->geometry();
    zoomBar_->adjustSize();
    zoomBar_->move(area.right() - zoomBar_->width() - 12, area.bottom() - zoomBar_->height() - 12);
    zoomBar_->raise();
}

bool BehaviorBlocksCanvas::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::Resize && watched == eventsScroll_->viewport())
    {
        PlaceValuePanel();
        PlaceZoomBar();
        // Room past the last stack: about a view's worth, so there is
        // always somewhere to put a stack and something to scroll to.
        const auto size = eventsScroll_->viewport()->size();
        static_cast<FreeStackLayout*>(eventsLayout_)->SetRoom(QSize(size.width() * 2 / 3, size.height() * 2 / 3));
    }
    if (event->type() == QEvent::Wheel && watched == eventsScroll_->viewport())
    {
        auto* wheel = static_cast<QWheelEvent*>(event);
        const auto delta = wheel->angleDelta();
        if (wheel->modifiers() & Qt::ControlModifier)
        {
            // A wheel notch is a step; a touchpad's small turns add up to one.
            wheelTurn_ += delta.y();
            const int steps = wheelTurn_ / QWheelEvent::DefaultDeltasPerStep;
            wheelTurn_ %= QWheelEvent::DefaultDeltasPerStep;
            if (steps != 0) ZoomPreview(zoom_ + steps * kZoomStep, wheel->position().toPoint());
            return true;
        }
        if ((wheel->modifiers() & Qt::ShiftModifier) && delta.y() != 0)
        {
            auto* across = eventsScroll_->horizontalScrollBar();
            across->setValue(across->value() - delta.y());
            return true;
        }
    }
    if (event->type() == QEvent::FocusIn)
        if (auto* line = qobject_cast<QLineEdit*>(watched); line && line->property("sagaValueSlot").isValid())
        {
            const auto owner = line->property("sagaValueOwner").toString().toStdString();
            // Typing in a block's box chooses the block, and its value is boxed in the C#.
            if (owner != selected_) Select(owner);
            codeSlotOwner_ = owner;
            codeSlotIndex_ = line->property("sagaValueSlot").toInt();
            ShowCodeLines();
            if (line->property("sagaValuePanel").toBool()) ShowValuePanel(codeSlotOwner_, codeSlotIndex_);
            else HideValuePanel();
        }
    return QWidget::eventFilter(watched, event);
}

void BehaviorBlocksCanvas::ShowValuePanel(const std::string& ownerId, int slot)
{
    const Measure measure = valuePanelEnabled_ ? SlotMeasure(projection_, ownerId, slot) : Measure{};
    auto* line = events_->findChild<QLineEdit*>(
        QString::fromStdString("saga.blocks.slot." + ownerId + "." + std::to_string(slot)));
    if (measure.kind == Measure::None || !line)
    {
        HideValuePanel();
        return;
    }
    // A float literal keeps its f; a value written as C# has no panel.
    QString text = line->text().trimmed();
    QString suffix;
    if (text.endsWith(QLatin1Char('f'), Qt::CaseInsensitive) || text.endsWith(QLatin1Char('d'), Qt::CaseInsensitive))
    {
        suffix = text.right(1);
        text.chop(1);
    }
    bool number = false;
    const double value = text.toDouble(&number);
    if (!number)
    {
        HideValuePanel();
        return;
    }
    // The panel's title is what the block does ("Face direction"), or the variable's name.
    QString title;
    QString note;
    if (const auto* block = FindBehaviorBlock(projection_, ownerId))
    {
        QStringList before;
        for (const auto& token : block->words)
        {
            if (token.kind == "slot" && token.slot == slot) break;
            if (token.kind == "w" || token.kind == "kw" || token.kind == "choice")
                before << QString::fromStdString(token.text).trimmed();
        }
        title = before.join(QLatin1Char(' ')).trimmed();
        if (!title.isEmpty()) title[0] = title[0].toUpper();
        for (const auto& entry : projection_.palette)
            if (entry.templateId == block->templateId) { note = QString::fromStdString(entry.description); break; }
    }
    else
    {
        for (const auto& type : projection_.behaviors)
            for (const auto& variable : type.variables)
                if (variable.id == ownerId) title = Humanize(variable.name);
        note = QStringLiteral("Where it starts when the game begins.");
    }
    if (title.isEmpty()) title = measure.label;

    const int dot = text.indexOf(QLatin1Char('.'));
    int decimals = dot < 0 ? 0 : std::min(3, static_cast<int>(text.size()) - dot - 1);
    double bottom = 0;
    double top = 10;
    switch (measure.kind)
    {
    case Measure::Angle: bottom = -180; top = 180; break;
    case Measure::Percent: top = std::max(200.0, RoundAbove(value, 200)); break;
    case Measure::Amount:
        if (value >= 0 && value <= 1) { top = 1; decimals = std::max(decimals, 2); }
        else top = RoundAbove(value, 10);
        break;
    case Measure::Count: bottom = 1; top = RoundAbove(value, 10); decimals = 0; break;
    default: top = RoundAbove(value, 10); break;
    }
    if (value < bottom) bottom = measure.kind == Measure::Angle ? bottom : -top;

    valueOwner_ = ownerId;
    valueSlot_ = slot;
    auto* viewport = eventsScroll_->viewport();
    if (!valuePanel_)
    {
        valuePanel_ = new QFrame(viewport);
        valuePanel_->setObjectName(QStringLiteral("SagaBlocksValuePanel"));
        valuePanel_->setFixedWidth(272);
        valueLink_ = new QWidget(viewport);
        valueLink_->setObjectName(QStringLiteral("SagaBlocksValueLink"));
        valueLink_->setAttribute(Qt::WA_StyledBackground);
        valueLink_->setAttribute(Qt::WA_TransparentForMouseEvents);
    }
    if (auto* old = valuePanel_->layout())
    {
        ClearLayout(old);
        delete old;
    }
    const auto chrome = ChromeFor(theme_);
    valuePanel_->setStyleSheet(QStringLiteral(
        "QFrame#SagaBlocksValuePanel { background: %1; border: 1px solid %2; border-left: 3px solid %3; }"
        " QLabel { color: %4; background: transparent; border: none; }"
        " QLabel#SagaBlocksValueNote, QLabel#SagaBlocksValueEnd, QLabel#SagaBlocksValueCaption { color: %5; }"
        " QDoubleSpinBox { background: %1; color: %4; border: 1px solid %3; padding: 4px 6px; }"
        " QSlider::groove:horizontal { height: 2px; background: %2; }"
        " QSlider::sub-page:horizontal { background: %3; }"
        " QSlider::handle:horizontal { width: 8px; height: 16px; margin: -7px 0; background: %1; border: 2px solid %3; }"
        " QToolButton { color: %5; border: none; background: transparent; }"
        " QToolButton#SagaBlocksValuePreset { color: %4; border: 1px solid %2; padding: 2px 6px; font-family: monospace; }"
        " QToolButton#SagaBlocksValuePreset:hover { border-color: %3; }")
        .arg(chrome.panel.name(), chrome.border.name(), chrome.accent.name(), chrome.text.name(), chrome.muted.name()));
    valueLink_->setStyleSheet(QStringLiteral("background: %1;").arg(chrome.accent.name()));
    auto* column = new QVBoxLayout(valuePanel_);
    column->setContentsMargins(16, 14, 12, 14);
    column->setSpacing(8);
    auto* head = new QHBoxLayout;
    auto* name = new QLabel(title, valuePanel_);
    name->setObjectName(QStringLiteral("SagaBlocksValueTitle"));
    name->setFont(SansFont(14, 600));
    name->setWordWrap(true);
    head->addWidget(name, 1);
    auto* close = new QToolButton(valuePanel_);
    close->setObjectName(QStringLiteral("SagaBlocksValueClose"));
    close->setText(QStringLiteral("x"));
    close->setIcon(MakeEditorIcon(EditorIcon::Close, EditorIconSurface::Theme, EditorIconColor::Mono));
    close->setToolTip(QStringLiteral("Close"));
    head->addWidget(close, 0, Qt::AlignTop);
    column->addLayout(head);
    if (!note.isEmpty())
    {
        auto* about = new QLabel(note, valuePanel_);
        about->setObjectName(QStringLiteral("SagaBlocksValueNote"));
        about->setFont(SansFont(12, 400));
        about->setWordWrap(true);
        column->addWidget(about);
    }

    AngleDial* dial = nullptr;
    if (measure.kind == Measure::Angle)
    {
        dial = new AngleDial(valuePanel_, chrome.accent, chrome.dots.isValid() ? chrome.dots : chrome.border,
                             chrome.text);
        dial->SetAngle(value);
        column->addWidget(dial, 0, Qt::AlignHCenter);
        auto* caption = new QLabel(twoD_ ? QStringLiteral("As on the screen. A positive angle turns to the left.")
                                         : QStringLiteral("Seen from above. A positive angle turns to the left."),
                                   valuePanel_);
        caption->setObjectName(QStringLiteral("SagaBlocksValueCaption"));
        caption->setFont(SansFont(11, 400));
        caption->setWordWrap(true);
        column->addWidget(caption);
    }
    auto* field = new QHBoxLayout;
    auto* label = new QLabel(measure.label, valuePanel_);
    label->setObjectName(QStringLiteral("SagaBlocksValueLabel"));
    label->setFont(SansFont(12, 600));
    field->addWidget(label);
    field->addStretch(1);
    auto* box = new QDoubleSpinBox(valuePanel_);
    box->setObjectName(QStringLiteral("SagaBlocksValueBox"));
    box->setDecimals(decimals);
    box->setRange(-1e9, 1e9);
    box->setSingleStep(measure.kind == Measure::Angle ? 15.0 : decimals > 0 ? std::pow(10.0, -decimals) : 1.0);
    if (!measure.unit.isEmpty())
        box->setSuffix(measure.unit == DegreeSign() || measure.unit == QLatin1String("%") ? measure.unit
                                                                                         : QLatin1Char(' ') + measure.unit);
    box->setValue(value);
    box->setButtonSymbols(QAbstractSpinBox::NoButtons);
    box->setFixedWidth(116);
    field->addWidget(box);
    column->addLayout(field);

    // The block shows the new number at once; the C# changes when the creator lets go.
    auto last = std::make_shared<QString>(line->text());
    const auto show = [this, ownerId, slot, decimals, suffix](double next)
    {
        if (auto* target = events_->findChild<QLineEdit*>(
                QString::fromStdString("saga.blocks.slot." + ownerId + "." + std::to_string(slot))))
            target->setText(QString::number(next, 'f', decimals) + suffix);
    };
    const auto commit = [this, ownerId, slot, decimals, suffix, last](double next)
    {
        const auto written = QString::number(next, 'f', decimals) + suffix;
        if (written == *last) return;
        *last = written;
        QTimer::singleShot(0, this, [this, ownerId, slot, written]
        { (void)Apply({.kind = "setSlot", .blockId = ownerId, .value = written.toStdString(), .slot = slot}); });
    };

    if (dial)
    {
        // The turns people reach for most, one press each.
        auto* presets = new QHBoxLayout;
        presets->setSpacing(4);
        for (const int preset : {-90, 0, 90, 180})
        {
            auto* button = new QToolButton(valuePanel_);
            button->setObjectName(QStringLiteral("SagaBlocksValuePreset"));
            button->setText(QString::number(preset) + DegreeSign());
            button->setProperty("sagaPreset", preset);
            QObject::connect(button, &QToolButton::clicked, valuePanel_, [box, commit, preset]
            {
                box->setValue(preset);
                commit(preset);
            });
            presets->addWidget(button);
        }
        presets->addStretch(1);
        column->addLayout(presets);
        dial->changed = [box, show](double next)
        {
            {
                const QSignalBlocker blocker(box);
                box->setValue(next);
            }
            show(next);
        };
        dial->released = commit;
        QObject::connect(box, &QDoubleSpinBox::valueChanged, valuePanel_, [dial, show](double next)
        {
            dial->SetAngle(next);
            show(next);
        });
    }
    else
    {
        const double scale = std::pow(10.0, decimals);
        auto* slider = new QSlider(Qt::Horizontal, valuePanel_);
        slider->setObjectName(QStringLiteral("SagaBlocksValueSlider"));
        slider->setRange(static_cast<int>(std::lround(bottom * scale)), static_cast<int>(std::lround(top * scale)));
        slider->setValue(static_cast<int>(std::lround(value * scale)));
        column->addWidget(slider);
        auto* ends = new QHBoxLayout;
        for (const double end : {bottom, top})
        {
            auto* endLabel = new QLabel(WithUnit(end, measure.kind == Measure::Amount ? decimals : 0, measure.unit),
                                        valuePanel_);
            endLabel->setObjectName(QStringLiteral("SagaBlocksValueEnd"));
            endLabel->setFont(MonoFont(11));
            ends->addWidget(endLabel);
            if (end == bottom) ends->addStretch(1);
        }
        column->addLayout(ends);
        QObject::connect(box, &QDoubleSpinBox::valueChanged, valuePanel_, [slider, scale, show](double next)
        {
            const QSignalBlocker blocker(slider);
            slider->setValue(static_cast<int>(std::lround(next * scale)));
            show(next);
        });
        QObject::connect(slider, &QSlider::valueChanged, valuePanel_, [box, slider, scale, show, commit](int step)
        {
            const double next = step / scale;
            {
                const QSignalBlocker blocker(box);
                box->setValue(next);
            }
            show(next);
            if (!slider->isSliderDown()) commit(next);
        });
        QObject::connect(slider, &QSlider::sliderReleased, valuePanel_, [slider, scale, commit]
        { commit(slider->value() / scale); });
    }
    QObject::connect(box, &QDoubleSpinBox::editingFinished, valuePanel_, [box, commit] { commit(box->value()); });
    QObject::connect(close, &QToolButton::clicked, this, [this] { HideValuePanel(); });
    valuePanel_->show();
    valueLink_->show();
    PlaceValuePanel();
}

void BehaviorBlocksCanvas::PlaceValuePanel()
{
    if (!valuePanel_ || valueOwner_.empty()) return;
    auto* line = events_->findChild<QLineEdit*>(
        QString::fromStdString("saga.blocks.slot." + valueOwner_ + "." + std::to_string(valueSlot_)));
    if (!line || !line->isVisible())
    {
        HideValuePanel();
        return;
    }
    auto* viewport = eventsScroll_->viewport();
    QWidget* box = line->parentWidget();
    // The panel stands to the right of the blocks, a line joining it to its number.
    QWidget* frame = box;
    while (frame->parentWidget() && frame->parentWidget() != events_ &&
           frame->property("blockId").toString().isEmpty())
        frame = frame->parentWidget();
    const QPoint slotAt = box->mapTo(viewport, QPoint(box->width(), box->height() / 2));
    const int blockRight = frame->mapTo(viewport, QPoint(frame->width(), 0)).x();
    // A wrapped note needs its height for the panel's fixed width.
    const int width = valuePanel_->width();
    auto* column = valuePanel_->layout();
    column->activate();
    valuePanel_->resize(width, column->hasHeightForWidth() ? column->heightForWidth(width)
                                                           : valuePanel_->sizeHint().height());
    const int x = std::clamp(blockRight + 64, 8, std::max(8, viewport->width() - width - 8));
    const int y = std::clamp(slotAt.y() - 40, 8, std::max(8, viewport->height() - valuePanel_->height() - 8));
    valuePanel_->move(x, y);
    const int linkLeft = std::max(slotAt.x(), blockRight);
    valueLink_->setGeometry(linkLeft, slotAt.y(), std::max(0, x - linkLeft), 1);
    valueLink_->setVisible(x > linkLeft);
    valueLink_->raise();
    valuePanel_->raise();
}

void BehaviorBlocksCanvas::HideValuePanel()
{
    valueOwner_.clear();
    valueSlot_ = -1;
    if (valuePanel_) valuePanel_->hide();
    if (valueLink_) valueLink_->hide();
}

} // namespace SagaEditor
