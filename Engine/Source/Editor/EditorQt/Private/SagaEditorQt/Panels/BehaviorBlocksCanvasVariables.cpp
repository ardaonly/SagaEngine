// SPDX-License-Identifier: MPL-2.0
/// @file BehaviorBlocksCanvasVariables.cpp
/// @brief The block canvas: the object's scripts, game numbers, watched values
///        and the variables list.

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

QString ReadableType(const std::string& type)
{
    if (type == "float" || type == "int" || type == "double" || type == "long") return QStringLiteral("number");
    if (type == "string") return QStringLiteral("text");
    if (type == "bool") return QStringLiteral("true or false");
    return QString::fromStdString(type);
}

} // namespace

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

} // namespace SagaEditor
