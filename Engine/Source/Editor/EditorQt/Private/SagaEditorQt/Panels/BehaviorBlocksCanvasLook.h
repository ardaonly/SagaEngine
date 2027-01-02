// SPDX-License-Identifier: MPL-2.0
/// @file BehaviorBlocksCanvasLook.h
/// @brief How the block canvas looks and drags: zoom, category colours,
///        line pictures, fonts, block shapes and drag data. Private to the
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

namespace SagaEditor::BehaviorBlocksCanvasDetail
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
inline double gBlockZoom = 1.0;
constexpr double kZoomStep = 0.1;

/// A length on the canvas at the current zoom. Zero stays zero.
inline int Z(int length)
{
    if (length == 0 || gBlockZoom == 1.0) return length;
    return std::max(1, static_cast<int>(std::lround(length * gBlockZoom)));
}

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
inline const char* ForEvent(std::string_view event)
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
inline const char* ForBlock(std::string_view id, std::string_view way)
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
    if (starts("api:M:SagaEngine.Scripting.ScriptAudio.")) return kSpeaker;
    if (starts("api:M:SagaEngine.Scripting.ScriptMicrophone.")) return kSpeaker;
    if (starts("api:M:SagaEngine.Scripting.ScriptWebcam.")) return kEye;
    if (starts("api:M:SagaEngine.Scripting.ScriptGraphics.")) return kColor;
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
inline std::string_view FirstChoice(const std::vector<BehaviorBlockToken>& words)
{
    for (const auto& token : words)
        if (token.kind == "choice") return token.text;
    return {};
}

} // namespace BlockIcons

inline QColor Hex(const char* value) { return QColor(QString::fromLatin1(value)); }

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

inline int CategoryOf(const std::string& id)
{
    for (int index = 0; index < kCategoryCount; ++index)
        if (id == kCategoryIds[index]) return index;
    return kCode;
}

inline QFont SansFont(int pixels, int weight)
{
    QFont font;
    font.setFamilies({QStringLiteral("Inter"), QStringLiteral("Segoe UI"), QStringLiteral("Helvetica Neue"),
        QStringLiteral("Arial")});
    font.setPixelSize(Z(pixels));
    font.setWeight(static_cast<QFont::Weight>(weight));
    return font;
}

inline QFont MonoFont(int pixels, int weight = 400)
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

inline Chrome ChromeColors(BlockTheme theme);

/// The chrome of a look, its gaps at the current zoom.
inline Chrome ChromeFor(BlockTheme theme)
{
    auto chrome = ChromeColors(theme);
    chrome.gap = Z(chrome.gap);
    chrome.inner = QMargins(Z(chrome.inner.left()), Z(chrome.inner.top()), Z(chrome.inner.right()),
        Z(chrome.inner.bottom()));
    return chrome;
}

inline Chrome ChromeColors(BlockTheme theme)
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

inline QColor CategoryColor(BlockTheme theme, int category)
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

inline Look LookFor(BlockTheme theme, int category, Part part)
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

inline QPainterPath RoundedPath(const QRectF& rect, Radii radius)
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

inline void PaintBlock(QWidget& widget, const Look& look, const QColor& accent)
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

inline bool AcceptsDrop(const QMimeData& mime, const QString& self)
{
    return mime.hasFormat(kTemplateMime) ||
        (mime.hasFormat(kBlockMime) && QString::fromUtf8(mime.data(kBlockMime)) != self);
}

inline std::shared_ptr<QMimeData> CopyMime(const QMimeData& source)
{
    auto copy = std::make_shared<QMimeData>();
    for (const auto& format : source.formats()) copy->setData(format, source.data(format));
    return copy;
}

using DropHandler = std::function<void(const QMimeData&)>;

/// Runs a drop after the drag is over: the drop can rebuild the canvas.
inline void DeferDrop(QWidget& widget, const DropHandler& drop, const QMimeData& mime)
{
    QTimer::singleShot(0, widget.window(), [drop, copy = CopyMime(mime)] { drop(*copy); });
}

inline QPoint ReadPoint(const QMimeData& mime, const char* format)
{
    const auto parts = mime.data(QString::fromLatin1(format)).split(',');
    return parts.size() == 2 ? QPoint(parts[0].toInt(), parts[1].toInt()) : QPoint();
}

/// How far a view scrolls this moment for a pointer in the band along its
/// edges: the nearer the edge, the faster. Nothing outside the view, so a
/// block taken to another panel does not scroll it.
inline QPoint EdgeStep(const QAbstractScrollArea& area, QPoint global)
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
inline QPoint ScrollBy(QAbstractScrollArea& area, QPoint step)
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
inline QAbstractScrollArea* StacksView(QWidget& source)
{
    for (QWidget* widget = &source; widget; widget = widget->parentWidget())
        if (widget->objectName() == QStringLiteral("SagaBehaviorBlocksCanvas"))
            return widget->findChild<QAbstractScrollArea*>(QStringLiteral("SagaBlocksEventsScroll"));
    return nullptr;
}

/// Drags a block's picture. The picture stays under the pointer where the
/// block was taken hold of, and the view scrolls when the pointer nears its edges.
inline void StartDrag(QWidget& source, const char* mimeType, const QByteArray& data, Qt::DropAction action, QPoint hold = {})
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

inline void StartDrag(QWidget& source, const char* mimeType, const QString& id, Qt::DropAction action, QPoint hold = {})
{
    StartDrag(source, mimeType, id.toUtf8(), action, hold);
}

} // namespace SagaEditor::BehaviorBlocksCanvasDetail
