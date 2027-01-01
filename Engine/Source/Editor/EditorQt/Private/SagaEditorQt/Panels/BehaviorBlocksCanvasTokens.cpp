// SPDX-License-Identifier: MPL-2.0
/// @file BehaviorBlocksCanvasTokens.cpp
/// @brief The block canvas: the words, choices and value slots inside a block.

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
// Small line pictures on the blocks, drawn on a 24 by 24 grid like the
// category glyphs: a flag for the game starting, an arrow for a turn, the
// way a block moves. Only the sentences show them; C# reads without.

constexpr const char* kColorNames[] = {
    "White", "Black", "Gray", "Red", "Orange", "Yellow", "Gold", "Green", "Blue", "Purple", "Pink", "Clear"};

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
bool HasMeasure(const BehaviorBlocksProjection& projection, const std::string& ownerId, int slot)
{
    return SlotMeasure(projection, ownerId, slot).kind != Measure::None;
}

} // namespace

} // namespace SagaEditor
