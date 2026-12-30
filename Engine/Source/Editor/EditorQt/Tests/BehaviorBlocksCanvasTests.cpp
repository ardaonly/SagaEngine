// SPDX-License-Identifier: MPL-2.0

#include "SagaEditorQt/Panels/BehaviorBlocksCanvas.h"
#include "SagaEditorQt/Style/CSharpHighlighter.h"

#include <gtest/gtest.h>

#include <QApplication>
#include <QComboBox>
#include <QCursor>
#include <QCoreApplication>
#include <QDoubleSpinBox>
#include <QFocusEvent>
#include <QSlider>
#include <QEnterEvent>
#include <QFrame>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QScrollArea>
#include <QScrollBar>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QPointer>
#include <QWheelEvent>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSplitter>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextLayout>
#include <QToolButton>

#include <algorithm>
#include <vector>

namespace
{
QApplication& Application()
{
    static const bool configured = [] { qputenv("QT_QPA_PLATFORM", "offscreen"); return true; }();
    (void)configured;
    if (auto* existing = qobject_cast<QApplication*>(QCoreApplication::instance())) return *existing;
    static int argc = 1;
    static char name[] = "SagaBehaviorBlocksCanvasTests";
    static char* argv[] = {name, nullptr};
    static QApplication application(argc, argv);
    return application;
}

// What the script tool returns for a Door with a field, a Rotate whose
// middle value is an expression, a plain C# line, and an if/else whose
// first body holds a Show.
constexpr const char* kProjection = R"json({
  "documentId": "door", "documentVersion": 1, "sourceHash": "sha256:x",
  "behaviors": [{"type": "Door", "missingEvents": ["OnStart"],
    "variables": [{"id": "Door/@fields/speed", "name": "speed", "type": "float", "constant": false,
      "slots": [{"name": "value", "kind": "Number", "value": "2", "editable": true}], "startLine": 3, "endLine": 3}],
    "events": [{
    "id": "Door/OnUpdate", "event": "OnUpdate", "label": "Every frame", "kind": "event", "startLine": 5, "blocks": [
      {"id": "Door/OnUpdate/0", "templateId": "motion.rotate", "category": "Motion", "label": "turn by {x} {y} {z}",
       "code": "Self.Rotate(0, 90 * deltaTime, 0);", "container": false, "bodies": [], "startLine": 7, "endLine": 7,
       "words": [{"t": "w", "x": "turn by"}, {"t": "slot", "x": "0", "slot": 0}, {"t": "slot", "x": "", "slot": 1},
                 {"t": "slot", "x": "0", "slot": 2}],
       "tokens": [{"t": "var", "x": "Self"}, {"t": "p", "x": "."}, {"t": "fn", "x": "Rotate"}, {"t": "p", "x": "("},
                  {"t": "slot", "x": "", "slot": 0}, {"t": "p", "x": ", "}, {"t": "slot", "x": "", "slot": 1},
                  {"t": "p", "x": ", "}, {"t": "slot", "x": "", "slot": 2}, {"t": "p", "x": ");"}],
       "slots": [{"name": "x", "kind": "Number", "value": "0", "editable": true},
                 {"name": "y", "kind": "Expression", "value": "90 * deltaTime", "editable": true},
                 {"name": "z", "kind": "Number", "value": "0", "editable": false}]},
      {"id": "Door/OnUpdate/1", "templateId": "", "category": "Code", "label": "", "code": "Console.Beep();",
       "container": false, "bodies": [], "slots": [], "startLine": 8, "endLine": 8,
       "words": [{"t": "code", "x": "Console.Beep();"}], "tokens": [{"t": "code", "x": "Console.Beep();"}]},
      {"id": "Door/OnUpdate/2", "templateId": "control.if-else", "category": "Control", "label": "if {condition}",
       "code": "if (speed > 1) ...", "container": true, "startLine": 9, "endLine": 16,
       "words": [{"t": "kw", "x": "if"}, {"t": "slot", "x": "", "slot": 0}],
       "tokens": [{"t": "kw", "x": "if"}, {"t": "p", "x": " ("}, {"t": "slot", "x": "", "slot": 0}, {"t": "p", "x": ")"}],
       "slots": [{"name": "condition", "kind": "Expression", "value": "speed > 1", "editable": true}],
       "bodies": [
         {"key": "", "label": "", "id": "Door/OnUpdate/2", "blocks": [
           {"id": "Door/OnUpdate/2/0", "templateId": "looks.visible", "category": "Looks", "label": "show {visible}",
            "code": "Self.Visible = true;", "container": false, "bodies": [], "startLine": 11, "endLine": 11,
            "words": [{"t": "w", "x": "show"}, {"t": "slot", "x": "", "slot": 0}],
            "tokens": [{"t": "var", "x": "Self"}, {"t": "p", "x": "."}, {"t": "var", "x": "Visible"},
                       {"t": "p", "x": " = "}, {"t": "slot", "x": "", "slot": 0}, {"t": "p", "x": ";"}],
            "slots": [{"name": "visible", "kind": "Toggle", "value": "true", "editable": true}]}]},
         {"key": "e", "label": "else", "id": "Door/OnUpdate/2/e", "blocks": []}]}]}]}],
  "palette": [
    {"templateId": "motion.rotate", "category": "Motion", "label": "turn by {x} {y} {z}",
     "code": "Self.Rotate({0}, {1}, {2});", "container": false, "bodies": 0,
     "slots": [{"name": "x", "kind": "Number", "default": "0"}, {"name": "y", "kind": "Number", "default": "90"},
               {"name": "z", "kind": "Number", "default": "0"}],
     "words": [{"t": "w", "x": "turn by"}, {"t": "slot", "x": "", "slot": 0}, {"t": "slot", "x": "", "slot": 1},
               {"t": "slot", "x": "", "slot": 2}],
     "tokens": [{"t": "fn", "x": "Rotate"}]},
    {"templateId": "looks.visible", "category": "Looks", "label": "show {visible}",
     "code": "Self.Visible = {0};", "container": false, "bodies": 0,
     "slots": [{"name": "visible", "kind": "Toggle", "default": "true"}],
     "words": [{"t": "w", "x": "show"}, {"t": "slot", "x": "", "slot": 0}], "tokens": [{"t": "var", "x": "Visible"}]},
    {"templateId": "control.if-else", "category": "Control", "label": "if {condition}",
     "code": "if ({0}) {} else {}", "container": true, "bodies": 2,
     "slots": [{"name": "condition", "kind": "Expression", "default": "true"}],
     "words": [{"t": "kw", "x": "if"}, {"t": "slot", "x": "", "slot": 0}], "tokens": [{"t": "kw", "x": "if"}]}]
})json";

constexpr const char* kSource =
    "public sealed class Door : SagaBehavior\n{\n    private float speed = 2;\n\n"
    "    public override void OnUpdate(float deltaTime)\n    {\n"
    "        Self.Rotate(0, 90 * deltaTime, 0);\n        Console.Beep();\n"
    "        if (speed > 1)\n        {\n            Self.Visible = true;\n        }\n"
    "        else\n        {\n        }\n    }\n}\n";

template <typename T> T* Find(QWidget& root, const QString& name)
{
    return root.findChild<T*>(name);
}

std::vector<QFrame*> Frames(QWidget& root, const char* name)
{
    std::vector<QFrame*> frames;
    for (auto* frame : root.findChildren<QFrame*>(QString::fromLatin1(name))) frames.push_back(frame);
    return frames;
}

bool HasLabel(QWidget& root, const QString& text)
{
    for (auto* label : root.findChildren<QLabel*>())
        if (label->text() == text) return true;
    return false;
}
} // namespace

TEST(BehaviorBlocksCanvasTests, ShowsBlocksAndTurnsGesturesIntoCSharpOperations)
{
    (void)Application();
    SagaEditor::BehaviorBlocksCanvas canvas;
    std::vector<SagaEditor::BehaviorBlockOperation> applied;
    canvas.SetOperationHandler([&](const SagaEditor::BehaviorBlockOperation& operation)
    { applied.push_back(operation); return std::string{}; });
    canvas.SetTheme(SagaEditor::BlockTheme::SwissLabel);
    canvas.SetSource(QStringLiteral("Door.cs"), QString::fromLatin1(kSource));
    canvas.Present(SagaEditor::ParseBehaviorBlocksProjection(kProjection));

    EXPECT_EQ(Frames(canvas, "SagaBlock").size(), 4u) << "rotate, plain C#, if/else and its child";
    EXPECT_EQ(Frames(canvas, "SagaBlockMiddle").size(), 1u) << "the else arm";
    EXPECT_EQ(Frames(canvas, "SagaVariable").size(), 1u);
    EXPECT_EQ(Frames(canvas, "SagaBlockHat").size(), 1u);
    ASSERT_NE(Find<QPushButton>(canvas, QStringLiteral("saga.blocks.palette.motion.rotate")), nullptr);
    ASSERT_NE(Find<QPushButton>(canvas, QStringLiteral("saga.blocks.palette.event.Door.OnStart")), nullptr)
        << "a missing event is a palette block";
    EXPECT_TRUE(HasLabel(canvas, QStringLiteral("Turn by"))) << "a block reads as a sentence";
    EXPECT_TRUE(HasLabel(canvas, QStringLiteral("Console.Beep();"))) << "C# with no block still shows";
    EXPECT_TRUE(HasLabel(canvas, QStringLiteral("Else")));
    EXPECT_EQ(Find<QLabel>(canvas, QStringLiteral("SagaBlocksFooterTitle"))->text(),
        QStringLiteral("The C# your blocks write \u00B7 Door.cs"));
    EXPECT_EQ(Find<QPlainTextEdit>(canvas, QStringLiteral("SagaBlocksCode"))->toPlainText(),
        QString::fromLatin1(kSource));

    auto* x = Find<QLineEdit>(canvas, QStringLiteral("saga.blocks.slot.Door/OnUpdate/0.0"));
    ASSERT_NE(x, nullptr);
    auto* y = Find<QLineEdit>(canvas, QStringLiteral("saga.blocks.slot.Door/OnUpdate/0.1"));
    ASSERT_NE(y, nullptr) << "an expression can be edited as text";
    EXPECT_EQ(y->text(), QStringLiteral("90 * deltaTime"));
    auto* z = Find<QLabel>(canvas, QStringLiteral("saga.blocks.slot.Door/OnUpdate/0.2"));
    ASSERT_NE(z, nullptr) << "a value that only C# can change is read-only";
    auto* condition = Find<QLineEdit>(canvas, QStringLiteral("saga.blocks.slot.Door/OnUpdate/2.0"));
    ASSERT_NE(condition, nullptr);
    EXPECT_EQ(condition->text(), QStringLiteral("speed > 1"));
    auto* speed = Find<QLineEdit>(canvas, QStringLiteral("saga.blocks.slot.Door/@fields/speed.0"));
    ASSERT_NE(speed, nullptr) << "a variable's starting value is editable";

    x->setText(QStringLiteral("12"));
    Q_EMIT x->editingFinished();
    Q_EMIT x->editingFinished(); // Return then focus loss: still one edit.
    QCoreApplication::processEvents();
    ASSERT_EQ(applied.size(), 1u);
    EXPECT_EQ(applied[0].kind, "setSlot");
    EXPECT_EQ(applied[0].blockId, "Door/OnUpdate/0");
    EXPECT_EQ(applied[0].slot, 0);
    EXPECT_EQ(applied[0].value, "12");

    y->setText(QStringLiteral("speed * deltaTime"));
    Q_EMIT y->editingFinished();
    QCoreApplication::processEvents();
    ASSERT_EQ(applied.size(), 2u);
    EXPECT_EQ(applied[1].value, "speed * deltaTime");

    Find<QToolButton>(canvas, QStringLiteral("saga.blocks.slot.Door/OnUpdate/2/0.0"))->click();
    QCoreApplication::processEvents();
    ASSERT_EQ(applied.size(), 3u);
    EXPECT_EQ(applied[2].blockId, "Door/OnUpdate/2/0");
    EXPECT_EQ(applied[2].value, "false");

    // Nothing selected: a palette block goes to the end of the first event.
    Find<QPushButton>(canvas, QStringLiteral("saga.blocks.palette.looks.visible"))->click();
    ASSERT_EQ(applied.size(), 4u);
    EXPECT_EQ(applied[3].kind, "insert");
    EXPECT_EQ(applied[3].parentId, "Door/OnUpdate");
    EXPECT_FALSE(applied[3].index.has_value());
    // A block selected: right after it. A container selected: inside it.
    canvas.Select("Door/OnUpdate/0");
    Find<QPushButton>(canvas, QStringLiteral("saga.blocks.palette.motion.rotate"))->click();
    ASSERT_EQ(applied.size(), 5u);
    EXPECT_EQ(applied[4].parentId, "Door/OnUpdate");
    EXPECT_EQ(applied[4].index, 1);
    EXPECT_EQ(canvas.Selected(), "Door/OnUpdate/1");
    canvas.Select("Door/OnUpdate/2");
    EXPECT_TRUE(canvas.AddFromPalette("looks.visible"));
    EXPECT_EQ(applied[5].parentId, "Door/OnUpdate/2");
    // Selecting a block shows its C# lines.
    EXPECT_EQ(Find<QPlainTextEdit>(canvas, QStringLiteral("SagaBlocksCode"))->extraSelections().size(), 8);

    Find<QPushButton>(canvas, QStringLiteral("saga.blocks.palette.event.Door.OnStart"))->click();
    ASSERT_EQ(applied.size(), 7u);
    EXPECT_EQ(applied[6].kind, "addEvent");
    EXPECT_EQ(applied[6].event, "OnStart");

    // A chip shows one category in the palette.
    Find<QToolButton>(canvas, QStringLiteral("saga.blocks.chip.Control"))->click();
    QCoreApplication::processEvents();
    EXPECT_EQ(Find<QPushButton>(canvas, QStringLiteral("saga.blocks.palette.motion.rotate")), nullptr);
    EXPECT_NE(Find<QPushButton>(canvas, QStringLiteral("saga.blocks.palette.control.if-else")), nullptr);
    Find<QToolButton>(canvas, QStringLiteral("saga.blocks.chip.Control"))->click();
    QCoreApplication::processEvents();
    EXPECT_NE(Find<QPushButton>(canvas, QStringLiteral("saga.blocks.palette.motion.rotate")), nullptr);

    // The same blocks in each look; Low depth reads as C#, in any look.
    canvas.SetTheme(SagaEditor::BlockTheme::CodeLine);
    QCoreApplication::processEvents();
    EXPECT_EQ(Frames(canvas, "SagaBlock").size(), 4u);
    EXPECT_FALSE(HasLabel(canvas, QStringLiteral("Rotate")));
    canvas.SetDepth(SagaEditor::BlockDepth::Low);
    QCoreApplication::processEvents();
    EXPECT_TRUE(HasLabel(canvas, QStringLiteral("Rotate")));
    canvas.SetDepth(SagaEditor::BlockDepth::Mixed);
    canvas.SetTheme(SagaEditor::BlockTheme::SoftPuzzle);
    QCoreApplication::processEvents();
    EXPECT_EQ(Frames(canvas, "SagaBlock").size(), 4u);
    EXPECT_EQ(Find<QComboBox>(canvas, QStringLiteral("SagaBlocksTheme"))->currentIndex(), 2);

    // A refused edit says why and puts the old value back.
    canvas.SetOperationHandler([](const SagaEditor::BehaviorBlockOperation&) { return std::string("nope"); });
    EXPECT_FALSE(canvas.AddFromPalette("motion.rotate"));
    EXPECT_EQ(Find<QLabel>(canvas, QStringLiteral("SagaBlocksStatus"))->text(), QStringLiteral("nope"));
    auto* soft = Find<QLineEdit>(canvas, QStringLiteral("saga.blocks.slot.Door/OnUpdate/0.0"));
    ASSERT_NE(soft, nullptr);
    soft->setText(QStringLiteral("fast"));
    Q_EMIT soft->editingFinished();
    QCoreApplication::processEvents();
    EXPECT_EQ(soft->text(), QStringLiteral("0"));
}

TEST(BehaviorBlocksCanvasTests, ABlockShowsTheCSharpLinesItWrites)
{
    (void)Application();
    SagaEditor::BehaviorBlocksCanvas canvas;
    canvas.SetSource(QStringLiteral("Door.cs"), QString::fromLatin1(kSource));
    canvas.Present(SagaEditor::ParseBehaviorBlocksProjection(kProjection));
    canvas.resize(900, 600);
    canvas.show();
    QApplication::processEvents();

    auto* code = Find<QPlainTextEdit>(canvas, QStringLiteral("SagaBlocksCode"));
    auto* note = Find<QLabel>(canvas, QStringLiteral("SagaBlocksFooterNote"));
    ASSERT_NE(code, nullptr);
    ASSERT_NE(note, nullptr);
    EXPECT_TRUE(code->extraSelections().isEmpty());
    EXPECT_FALSE(note->isVisible()) << "nothing chosen, nothing to say";

    // Choosing the if/else marks every line it writes and says which they are.
    canvas.Select("Door/OnUpdate/2");
    QApplication::processEvents();
    ASSERT_EQ(code->extraSelections().size(), 8);
    EXPECT_EQ(code->extraSelections().front().cursor.blockNumber(), 8) << "line 9";
    EXPECT_EQ(code->textCursor().blockNumber(), 8) << "the C# moves to the chosen block";
    EXPECT_TRUE(note->isVisible());
    EXPECT_EQ(note->text(), QStringLiteral("Lines 9 to 16 come from this block"));
    const auto chosen = code->extraSelections().front().format.background().color().alpha();

    // Pointing at another block previews its line, lighter, without losing the choice.
    QFrame* rotate = nullptr;
    for (auto* frame : Frames(canvas, "SagaBlock"))
        if (frame->property("blockId").toString() == QStringLiteral("Door/OnUpdate/0")) rotate = frame;
    ASSERT_NE(rotate, nullptr);
    QEnterEvent enter(QPointF(4, 4), QPointF(4, 4), QPointF(4, 4));
    QApplication::sendEvent(rotate, &enter);
    ASSERT_EQ(code->extraSelections().size(), 9);
    EXPECT_EQ(code->extraSelections().front().cursor.blockNumber(), 6) << "line 7";
    EXPECT_LT(code->extraSelections().front().format.background().color().alpha(), chosen);
    EXPECT_EQ(note->text(), QStringLiteral("Lines 9 to 16 come from this block")) << "the note stays on the choice";
    EXPECT_EQ(canvas.Selected(), "Door/OnUpdate/2");
    EXPECT_EQ(code->textCursor().blockNumber(), 8) << "pointing does not move the C#";
    QEvent leave(QEvent::Leave);
    QApplication::sendEvent(rotate, &leave);
    EXPECT_EQ(code->extraSelections().size(), 8);
    EXPECT_EQ(note->text(), QStringLiteral("Lines 9 to 16 come from this block"));

    // And a C# line finds its block.
    code->setTextCursor(QTextCursor(code->document()->findBlockByNumber(10)));
    EXPECT_EQ(canvas.Selected(), "Door/OnUpdate/2/0");
    EXPECT_EQ(note->text(), QStringLiteral("Line 11 comes from this block"));

    canvas.Select({});
    EXPECT_TRUE(code->extraSelections().isEmpty());
    EXPECT_FALSE(note->isVisible());
}

TEST(BehaviorBlocksCanvasTests, AChosenValueIsBoxedInItsLineOfCSharp)
{
    (void)Application();
    SagaEditor::BehaviorBlocksCanvas canvas;
    canvas.SetSource(QStringLiteral("Door.cs"), QString::fromLatin1(kSource));
    canvas.Present(SagaEditor::ParseBehaviorBlocksProjection(kProjection));
    canvas.SetCodePlacement(SagaEditor::BlockCodePlacement::Beside);
    canvas.resize(1100, 600);
    canvas.show();
    QApplication::processEvents();
    auto* code = Find<QPlainTextEdit>(canvas, QStringLiteral("SagaBlocksCode"));
    ASSERT_NE(code, nullptr);
    // The C# beside the blocks has its line numbers, as a code editor does.
    auto* numbers = Find<QWidget>(canvas, QStringLiteral("SagaBlocksCodeLineNumbers"));
    ASSERT_NE(numbers, nullptr);
    EXPECT_GT(numbers->width(), 0);
    EXPECT_GE(code->viewport()->x(), numbers->width());
    EXPECT_TRUE(canvas.ChosenPlace().isEmpty()) << "nothing chosen";

    // Beside the C#, the palette waits behind Add a block, so the blocks and
    // their code share the width.
    auto* toggle = Find<QToolButton>(canvas, QStringLiteral("SagaBlocksPaletteToggle"));
    auto* chips = Find<QWidget>(canvas, QStringLiteral("SagaBlocksChips"));
    auto* search = Find<QLineEdit>(canvas, QStringLiteral("SagaBlocksSearch"));
    ASSERT_NE(toggle, nullptr);
    ASSERT_NE(chips, nullptr);
    ASSERT_NE(search, nullptr);
    EXPECT_TRUE(toggle->isVisible());
    EXPECT_FALSE(canvas.PaletteShown());
    EXPECT_FALSE(chips->isVisible());
    EXPECT_FALSE(search->isVisible());
    toggle->click();
    EXPECT_TRUE(canvas.PaletteShown());
    EXPECT_TRUE(chips->isVisible());
    EXPECT_TRUE(search->isVisible());
    toggle->click();
    EXPECT_FALSE(search->isVisible());
    canvas.SetCodePlacement(SagaEditor::BlockCodePlacement::Below);
    EXPECT_TRUE(canvas.PaletteShown()) << "under the blocks the palette keeps its place";
    EXPECT_FALSE(toggle->isVisible());
    canvas.SetCodePlacement(SagaEditor::BlockCodePlacement::Beside);
    EXPECT_FALSE(canvas.PaletteShown());

    // Beside the C#, a picker names the method the blocks show, and a note
    // says the blocks are the file's own code.
    auto* picker = Find<QComboBox>(canvas, QStringLiteral("SagaBlocksEventPicker"));
    auto* linked = Find<QLabel>(canvas, QStringLiteral("SagaBlocksSourceLinked"));
    ASSERT_NE(picker, nullptr);
    ASSERT_NE(linked, nullptr);
    EXPECT_TRUE(picker->isVisible());
    ASSERT_EQ(picker->count(), 1);
    EXPECT_EQ(picker->itemText(0), QStringLiteral("OnUpdate"));
    EXPECT_EQ(canvas.ShownEvent(), QStringLiteral("OnUpdate"));
    EXPECT_TRUE(linked->isVisible());
    EXPECT_TRUE(linked->toolTip().contains(QStringLiteral("Door.cs")));
    canvas.ShowEvent("Door/OnUpdate");
    EXPECT_EQ(canvas.Selected(), "Door/OnUpdate") << "the method's hat block is chosen";
    canvas.SetCodePlacement(SagaEditor::BlockCodePlacement::Below);
    EXPECT_FALSE(picker->isVisible()) << "under the blocks the C# needs no picker";
    EXPECT_FALSE(linked->isVisible());
    canvas.SetCodePlacement(SagaEditor::BlockCodePlacement::Beside);
    canvas.Select({});

    const auto boxed = [&]() -> QString
    {
        for (const auto& selection : code->extraSelections())
            if (selection.cursor.hasSelection()) return selection.cursor.selectedText();
        return {};
    };
    const auto choose = [&](const char* name)
    {
        auto* box = Find<QLineEdit>(canvas, QString::fromLatin1(name));
        EXPECT_NE(box, nullptr) << name;
        if (!box) return;
        QFocusEvent focus(QEvent::FocusIn);
        QApplication::sendEvent(box, &focus);
    };

    // Typing in the turn's first box chooses its block and boxes its own 0,
    // not the second one on the same line.
    choose("saga.blocks.slot.Door/OnUpdate/0.0");
    EXPECT_EQ(canvas.Selected(), "Door/OnUpdate/0");
    ASSERT_TRUE(canvas.ChosenValueSpan());
    const auto line = code->document()->findBlockByNumber(6);
    EXPECT_EQ(canvas.ChosenValueSpan()->first - line.position(), line.text().indexOf(QStringLiteral("(0")) + 1);
    EXPECT_EQ(boxed(), QStringLiteral("0"));
    EXPECT_EQ(canvas.ChosenPlace(), QStringLiteral("Door.cs / OnUpdate / Line 7"));
    choose("saga.blocks.slot.Door/OnUpdate/0.1");
    EXPECT_EQ(boxed(), QStringLiteral("90 * deltaTime"));

    // A field's starting value is boxed where the field is written.
    choose("saga.blocks.slot.Door/@fields/speed.0");
    EXPECT_EQ(boxed(), QStringLiteral("2"));
    EXPECT_EQ(canvas.ChosenPlace(), QStringLiteral("Door.cs / speed / Line 3"));

    // Choosing another block lets the value go.
    canvas.Select("Door/OnUpdate/1");
    EXPECT_FALSE(canvas.ChosenValueSpan());
    EXPECT_TRUE(boxed().isEmpty());
    EXPECT_EQ(canvas.ChosenPlace(), QStringLiteral("Door.cs / OnUpdate / Line 8"));
}

TEST(BehaviorBlocksCanvasTests, HighAndMixedShowReadableNamesAndLowShowsCSharpIdentifiers)
{
    (void)Application();
    std::string projection = kProjection;
    const std::string speed = R"("name": "speed")";
    const auto at = projection.find(speed);
    ASSERT_NE(at, std::string::npos);
    projection.replace(at, speed.size(), R"("name": "_maxHP2Value")");

    SagaEditor::BehaviorBlocksCanvas canvas;
    canvas.SetSource(QStringLiteral("Door.cs"), QString::fromLatin1(kSource));
    canvas.Present(SagaEditor::ParseBehaviorBlocksProjection(projection));
    const auto nameBox = [&]() -> QFrame*
    {
        for (auto* variable : Frames(canvas, "SagaVariable"))
            for (auto* box : variable->findChildren<QFrame*>(QStringLiteral("SagaSlotBox")))
                if (!box->toolTip().isEmpty() || HasLabel(*box, QStringLiteral("_maxHP2Value"))) return box;
        return nullptr;
    };

    EXPECT_TRUE(HasLabel(canvas, QStringLiteral("Max HP 2 Value")));
    EXPECT_FALSE(HasLabel(canvas, QStringLiteral("_maxHP2Value")));
    ASSERT_NE(nameBox(), nullptr);
    EXPECT_EQ(nameBox()->toolTip(), QStringLiteral("In C#: _maxHP2Value")) << "the C# name is one hover away";
    EXPECT_TRUE(HasLabel(canvas, QStringLiteral("Door"))) << "a one-word behavior keeps its name";

    canvas.SetDepth(SagaEditor::BlockDepth::Low);
    EXPECT_TRUE(HasLabel(canvas, QStringLiteral("_maxHP2Value"))) << "the Low level shows the C# name";
    EXPECT_FALSE(HasLabel(canvas, QStringLiteral("Max HP 2 Value")));

    canvas.SetDepth(SagaEditor::BlockDepth::Mixed);
    canvas.SetTheme(SagaEditor::BlockTheme::CodeLine);
    QCoreApplication::processEvents();
    EXPECT_TRUE(HasLabel(canvas, QStringLiteral("Max HP 2 Value"))) << "the dark look still reads names as words";
    EXPECT_FALSE(HasLabel(canvas, QStringLiteral("_maxHP2Value")));
}

TEST(BehaviorBlocksCanvasTests, HighReadsAsSentencesWithPicturesAndLowAsCSharpInEveryLook)
{
    (void)Application();
    SagaEditor::BehaviorBlocksCanvas canvas;
    canvas.SetSource(QStringLiteral("Door.cs"), QString::fromLatin1(kSource));
    canvas.Present(SagaEditor::ParseBehaviorBlocksProjection(kProjection));
    canvas.resize(900, 600);
    canvas.show();
    QApplication::processEvents();

    for (const auto theme : {SagaEditor::BlockTheme::SwissLabel, SagaEditor::BlockTheme::CodeLine,
                             SagaEditor::BlockTheme::SoftPuzzle})
    {
        canvas.SetTheme(theme);
        for (const auto depth : {SagaEditor::BlockDepth::High, SagaEditor::BlockDepth::Mixed})
        {
            canvas.SetDepth(depth);
            QApplication::processEvents();
            EXPECT_TRUE(HasLabel(canvas, QStringLiteral("Turn by"))) << "a sentence, whatever the look";
            EXPECT_TRUE(HasLabel(canvas, QStringLiteral("Every frame")));
            EXPECT_FALSE(HasLabel(canvas, QStringLiteral("Rotate")));
            EXPECT_FALSE(HasLabel(canvas, QStringLiteral("Self")));
            EXPECT_FALSE(HasLabel(canvas, QStringLiteral("OnUpdate")));
            EXPECT_FALSE(canvas.ShowsCode());
            // A sentence has pictures, and its yes or no box says yes or no.
            EXPECT_FALSE(canvas.findChildren<QWidget*>(QStringLiteral("saga.blocks.icon")).isEmpty());
            auto* shown = Find<QToolButton>(canvas, QStringLiteral("saga.blocks.slot.Door/OnUpdate/2/0.0"));
            ASSERT_NE(shown, nullptr);
            EXPECT_EQ(shown->text(), QStringLiteral("yes"));
        }
        canvas.SetDepth(SagaEditor::BlockDepth::Low);
        QApplication::processEvents();
        EXPECT_TRUE(canvas.ShowsCode());
        EXPECT_TRUE(HasLabel(canvas, QStringLiteral("Rotate"))) << "the engine call, whatever the look";
        EXPECT_TRUE(HasLabel(canvas, QStringLiteral("OnUpdate"))) << "the stack names its C# method";
        EXPECT_FALSE(HasLabel(canvas, QStringLiteral("Turn by")));
        EXPECT_FALSE(HasLabel(canvas, QStringLiteral("Every frame")));
        EXPECT_TRUE(canvas.findChildren<QWidget*>(QStringLiteral("saga.blocks.icon")).isEmpty()) << "C# reads without pictures";
        auto* shown = Find<QToolButton>(canvas, QStringLiteral("saga.blocks.slot.Door/OnUpdate/2/0.0"));
        ASSERT_NE(shown, nullptr);
        EXPECT_EQ(shown->text(), QStringLiteral("true"));
    }
}

TEST(BehaviorBlocksCanvasTests, NewScriptAsksForAnotherScriptAndSaysWhyNot)
{
    (void)Application();
    SagaEditor::BehaviorBlocksCanvas canvas;
    canvas.SetSource(QStringLiteral("Door.cs"), QString::fromLatin1(kSource));
    canvas.Present(SagaEditor::ParseBehaviorBlocksProjection(kProjection));
    canvas.show();
    QApplication::processEvents();
    const auto newScript = [&canvas]() -> QToolButton*
    {
        for (auto* button : canvas.findChildren<QToolButton*>())
            if (button->property("action").toString() == QStringLiteral("saga.blocks.new-script")) return button;
        return nullptr;
    };
    EXPECT_EQ(newScript(), nullptr) << "no button when nothing makes scripts";

    int asked = 0;
    std::string answer;
    canvas.SetNewScriptHandler([&] { ++asked; return answer; });
    ASSERT_NE(newScript(), nullptr);
    EXPECT_EQ(newScript()->text(), QStringLiteral("+ New script"));
    newScript()->click();
    QApplication::processEvents();
    EXPECT_EQ(asked, 1);
    answer = "Select an object in an open scene first.";
    newScript()->click();
    QApplication::processEvents();
    EXPECT_EQ(asked, 2);
    EXPECT_EQ(Find<QLabel>(canvas, QStringLiteral("SagaBlocksStatus"))->text(),
              QStringLiteral("Select an object in an open scene first."));
}

TEST(BehaviorBlocksCanvasTests, TheObjectsScriptsAreListedAboveItsBlocks)
{
    (void)Application();
    SagaEditor::BehaviorBlocksCanvas canvas;
    canvas.SetSource(QStringLiteral("Door.cs"), QString::fromLatin1(kSource));
    canvas.Present(SagaEditor::ParseBehaviorBlocksProjection(kProjection));
    canvas.show();
    QApplication::processEvents();
    EXPECT_EQ(Find<QWidget>(canvas, QStringLiteral("saga.blocks.object-scripts")), nullptr);

    std::vector<std::size_t> opened;
    canvas.SetObjectScripts({"Door", "DoorScript2"}, 0, [&](std::size_t index) { opened.push_back(index); });
    auto* first = Find<QToolButton>(canvas, QStringLiteral("saga.blocks.object-script.0"));
    auto* second = Find<QToolButton>(canvas, QStringLiteral("saga.blocks.object-script.1"));
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    EXPECT_TRUE(first->isChecked()) << "the open script is marked";
    EXPECT_FALSE(second->isChecked());
    EXPECT_EQ(second->text(), QStringLiteral("Door Script 2"));
    second->click();
    QApplication::processEvents();
    EXPECT_EQ(opened, (std::vector<std::size_t>{1}));

    canvas.SetObjectScripts({}, -1, {});
    EXPECT_EQ(Find<QWidget>(canvas, QStringLiteral("saga.blocks.object-scripts")), nullptr);
}

TEST(BehaviorBlocksCanvasTests, TheBlockLevelAndCodePlacementShapeTheCanvas)
{
    (void)Application();
    // The same palette with the rotate block marked as a low-level block.
    std::string projection = kProjection;
    const std::string rotate = R"("templateId": "motion.rotate", "category": "Motion", "label": "turn by {x} {y} {z}",
     "code": "Self.Rotate({0}, {1}, {2});")";
    const auto at = projection.find(rotate);
    ASSERT_NE(at, std::string::npos);
    projection.insert(at, R"("level": "Low", )");

    SagaEditor::BehaviorBlocksCanvas canvas;
    canvas.SetSource(QStringLiteral("Door.cs"), QString::fromLatin1(kSource));
    canvas.Present(SagaEditor::ParseBehaviorBlocksProjection(projection));
    canvas.resize(900, 600);
    canvas.show();
    QApplication::processEvents();

    EXPECT_EQ(Find<QToolButton>(canvas, QStringLiteral("SagaBlocksMoreControl")), nullptr)
        << "mixed depth keeps every block in place";

    canvas.SetDepth(SagaEditor::BlockDepth::High);
    auto* more = Find<QToolButton>(canvas, QStringLiteral("SagaBlocksMoreControl"));
    ASSERT_NE(more, nullptr) << "high depth tucks low-level blocks away";
    EXPECT_EQ(more->text(), QStringLiteral("More control (1)"));
    auto* moreBlocks = Find<QWidget>(canvas, QStringLiteral("SagaBlocksMoreControlBlocks"));
    ASSERT_NE(moreBlocks, nullptr);
    EXPECT_FALSE(moreBlocks->isVisible());
    auto* rotateBlock = Find<QPushButton>(canvas, QStringLiteral("saga.blocks.palette.motion.rotate"));
    ASSERT_NE(rotateBlock, nullptr);
    EXPECT_EQ(rotateBlock->parentWidget(), moreBlocks);
    more->click();
    QApplication::processEvents();
    EXPECT_TRUE(moreBlocks->isVisible()) << "the creator can open More control";
    EXPECT_NE(Find<QPushButton>(canvas, QStringLiteral("saga.blocks.palette.looks.visible"))->parentWidget(),
              moreBlocks);

    auto* footer = Find<QWidget>(canvas, QStringLiteral("SagaBlocksFooter"));
    auto* split = Find<QSplitter>(canvas, QStringLiteral("SagaBlocksSplit"));
    ASSERT_NE(footer, nullptr);
    ASSERT_NE(split, nullptr);
    canvas.SetCodePlacement(SagaEditor::BlockCodePlacement::Hidden);
    QApplication::processEvents();
    EXPECT_FALSE(footer->isVisible());
    canvas.SetCodePlacement(SagaEditor::BlockCodePlacement::Beside);
    QApplication::processEvents();
    EXPECT_TRUE(footer->isVisible());
    EXPECT_EQ(split->orientation(), Qt::Horizontal);
    ASSERT_EQ(split->sizes().size(), 2);
    EXPECT_GE(split->sizes()[1] * 5, split->width() * 2 - 10) << "the C# beside the blocks gets two parts in five";
    canvas.SetCodePlacement(SagaEditor::BlockCodePlacement::Below);
    EXPECT_EQ(split->orientation(), Qt::Vertical);
    EXPECT_EQ(canvas.CodePlacement(), SagaEditor::BlockCodePlacement::Below);

    canvas.SetDepth(SagaEditor::BlockDepth::Low);
    EXPECT_EQ(Find<QToolButton>(canvas, QStringLiteral("SagaBlocksMoreControl")), nullptr);
}

TEST(BehaviorBlocksCanvasTests, RemovingPhysicsClearsOnlyTheMissingCategory)
{
    (void)Application();
    SagaEditor::BehaviorBlocksCanvas canvas;
    canvas.SetSource(QStringLiteral("Door.cs"), QString::fromLatin1(kSource));
    const auto original = SagaEditor::ParseBehaviorBlocksProjection(kProjection);
    auto enabled = original;
    SagaEditor::BehaviorBlockTemplate jump;
    jump.templateId = "physics.jump";
    jump.category = "Physics";
    jump.label = "jump";
    jump.code = "Physics.Jump(2);";
    jump.words = {{"w", "jump", -1}};
    enabled.palette.push_back(jump);
    canvas.Present(enabled);
    auto* physics = Find<QToolButton>(canvas, QStringLiteral("saga.blocks.chip.Physics"));
    ASSERT_NE(physics, nullptr);
    physics->click();
    const auto rotate = QStringLiteral("saga.blocks.palette.motion.rotate");
    EXPECT_EQ(Find<QPushButton>(canvas, rotate), nullptr);
    EXPECT_NE(Find<QPushButton>(canvas, QStringLiteral("saga.blocks.palette.physics.jump")), nullptr);

    canvas.Present(original);
    EXPECT_EQ(Find<QToolButton>(canvas, QStringLiteral("saga.blocks.chip.Physics")), nullptr);
    EXPECT_NE(Find<QPushButton>(canvas, rotate), nullptr);

    canvas.SetPaletteCategory("Control");
    canvas.Present(enabled);
    canvas.Present(original);
    EXPECT_EQ(Find<QPushButton>(canvas, rotate), nullptr);
    EXPECT_NE(Find<QPushButton>(canvas, QStringLiteral("saga.blocks.palette.control.if-else")), nullptr);
}

TEST(BehaviorBlocksCanvasTests, NewCategoriesGetChipsThatWrapInANarrowBox)
{
    (void)Application();
    SagaEditor::BehaviorBlocksCanvas canvas;
    std::vector<SagaEditor::BehaviorBlockOperation> applied;
    canvas.SetOperationHandler([&](const SagaEditor::BehaviorBlockOperation& operation)
    { applied.push_back(operation); return std::string{}; });
    canvas.SetTheme(SagaEditor::BlockTheme::SwissLabel);
    canvas.SetSource(QStringLiteral("Door.cs"), QString::fromLatin1(kSource));
    auto projection = SagaEditor::ParseBehaviorBlocksProjection(kProjection);
    SagaEditor::BehaviorBlockTemplate add;
    add.templateId = "list.add";
    add.category = "Lists";
    add.label = "add {item} to {list}";
    add.code = "{1}.Add({0});";
    add.words = {{"w", "add", -1}};
    projection.palette.push_back(add);
    canvas.Present(projection);
    canvas.resize(320, 600);
    canvas.show();
    QApplication::processEvents();

    for (const char* id : {"Detect", "Math", "Lists"})
        EXPECT_NE(Find<QToolButton>(canvas, QStringLiteral("saga.blocks.chip.%1").arg(QLatin1String(id))), nullptr) << id;
    // Every chip stays inside the box; the row wraps instead of running off the edge.
    auto* chips = Find<QWidget>(canvas, QStringLiteral("SagaBlocksChips"));
    ASSERT_NE(chips, nullptr);
    int rows = 0;
    int lastTop = -1;
    for (auto* chip : chips->findChildren<QToolButton*>())
    {
        EXPECT_LE(chip->geometry().right(), chips->width()) << chip->objectName().toStdString();
        if (chip->geometry().top() != lastTop) ++rows;
        lastTop = chip->geometry().top();
    }
    EXPECT_GE(rows, 2);

    Find<QToolButton>(canvas, QStringLiteral("saga.blocks.chip.Lists"))->click();
    QApplication::processEvents();
    EXPECT_NE(Find<QPushButton>(canvas, QStringLiteral("saga.blocks.palette.list.add")), nullptr);
    EXPECT_EQ(Find<QPushButton>(canvas, QStringLiteral("saga.blocks.palette.motion.rotate")), nullptr);

    // A variable can be a list of numbers or texts.
    auto* kind = Find<QComboBox>(canvas, QStringLiteral("saga.blocks.variable-kind.Door"));
    ASSERT_NE(kind, nullptr);
    EXPECT_NE(kind->findData(QStringLiteral("NumberList")), -1);
    EXPECT_NE(kind->findData(QStringLiteral("TextList")), -1);
}

namespace
{
QColor ColorAt(const QTextDocument& document, int position)
{
    const QTextBlock block = document.findBlock(position);
    for (const auto& range : block.layout()->formats())
        if (position - block.position() >= range.start && position - block.position() < range.start + range.length)
            return range.format.foreground().color();
    return {};
}
}

TEST(BehaviorBlocksCanvasTests, CodeReadsInTheSameColorsBeforeAndAfterTheScriptToolNamesIt)
{
    (void)Application();
    const QString code = QStringLiteral("public class Door { void Open() { speed = 2.5f; Log.Info(\"hi\"); } }");
    for (const bool dark : {false, true})
    {
        QTextDocument typed(code);
        SagaEditor::CSharpCodeHighlighter lexical(&typed);
        lexical.SetDark(dark);
        lexical.rehighlight();

        QTextDocument named(code);
        SagaEditor::CSharpCodeHighlighter semantic(&named);
        semantic.SetDark(dark);
        semantic.SetSemantic({{0, 6, QStringLiteral("keyword")}, {7, 5, QStringLiteral("keyword")},
                              {13, 4, QStringLiteral("class name")}, {20, 4, QStringLiteral("keyword")},
                              {25, 4, QStringLiteral("method name")}});
        for (const int at : {0, 7, 20})
        {
            EXPECT_TRUE(ColorAt(typed, at).isValid()) << at;
            EXPECT_EQ(ColorAt(typed, at), ColorAt(named, at)) << "keyword at " << at << " dark " << dark;
        }
        EXPECT_EQ(ColorAt(typed, 25), ColorAt(named, 25)) << "method name, dark " << dark;
        EXPECT_NE(ColorAt(typed, 0), ColorAt(typed, 25));
    }
    const QFont font = SagaEditor::CodeFont(13);
    EXPECT_TRUE(font.fixedPitch());
}

TEST(BehaviorBlocksCanvasTests, TheSideListShowsTheCategoriesBesideTheBlocks)
{
    (void)Application();
    SagaEditor::BehaviorBlocksCanvas canvas;
    canvas.SetTheme(SagaEditor::BlockTheme::SwissLabel);
    canvas.Present(SagaEditor::ParseBehaviorBlocksProjection(kProjection));
    bool packagesOpened = false;
    canvas.SetOpenPackages([&packagesOpened] { packagesOpened = true; });
    canvas.SetPaletteSideList(true);

    auto* list = Find<QWidget>(canvas, QStringLiteral("SagaBlocksCategoryList"));
    ASSERT_NE(list, nullptr);
    EXPECT_TRUE(list->isVisibleTo(&canvas));
    EXPECT_FALSE(Find<QWidget>(canvas, QStringLiteral("SagaBlocksChips"))->isVisibleTo(&canvas));
    EXPECT_FALSE(HasLabel(canvas, QStringLiteral("Add a block"))) << "the search heads the list";
    // One category at a time, the events first.
    auto* events = list->findChild<QToolButton*>(QStringLiteral("saga.blocks.chip.Events"));
    ASSERT_NE(events, nullptr);
    EXPECT_TRUE(events->isChecked());
    EXPECT_NE(Find<QPushButton>(canvas, QStringLiteral("saga.blocks.palette.event.Door.OnStart")), nullptr);
    EXPECT_EQ(Find<QPushButton>(canvas, QStringLiteral("saga.blocks.palette.motion.rotate")), nullptr);
    EXPECT_FALSE(canvas.findChildren<QLabel*>(QStringLiteral("SagaBlocksPaletteAdd")).isEmpty())
        << "each block in the list ends with a +";

    list->findChild<QToolButton*>(QStringLiteral("saga.blocks.chip.Motion"))->click();
    ASSERT_NE(Find<QPushButton>(canvas, QStringLiteral("saga.blocks.palette.motion.rotate")), nullptr);
    EXPECT_EQ(Find<QPushButton>(canvas, QStringLiteral("saga.blocks.palette.event.Door.OnStart")), nullptr);
    list->findChild<QToolButton*>(QStringLiteral("saga.blocks.chip.Motion"))->click();
    EXPECT_NE(Find<QPushButton>(canvas, QStringLiteral("saga.blocks.palette.motion.rotate")), nullptr)
        << "pressing the open category again keeps it open";

    // A search looks through every category.
    canvas.SetPaletteFilter(QStringLiteral("show"));
    EXPECT_NE(Find<QPushButton>(canvas, QStringLiteral("saga.blocks.palette.looks.visible")), nullptr);
    canvas.SetPaletteFilter({});

    auto* addPackage = Find<QToolButton>(canvas, QStringLiteral("SagaBlocksAddPackage"));
    ASSERT_NE(addPackage, nullptr);
    EXPECT_TRUE(addPackage->isVisibleTo(&canvas));
    addPackage->click();
    EXPECT_TRUE(packagesOpened);

    canvas.SetPaletteSideList(false);
    EXPECT_FALSE(list->isVisibleTo(&canvas));
    EXPECT_TRUE(Find<QWidget>(canvas, QStringLiteral("SagaBlocksChips"))->isVisibleTo(&canvas));
    EXPECT_NE(Find<QToolButton>(canvas, QStringLiteral("saga.blocks.chip.Motion")), nullptr);
}

TEST(BehaviorBlocksCanvasTests, AChosenMeasureInTheSideListOpensItsValuePanel)
{
    (void)Application();
    SagaEditor::BehaviorBlocksCanvas canvas;
    std::vector<SagaEditor::BehaviorBlockOperation> applied;
    canvas.SetOperationHandler([&](const SagaEditor::BehaviorBlockOperation& operation)
    { applied.push_back(operation); return std::string{}; });
    canvas.SetTheme(SagaEditor::BlockTheme::SwissLabel);
    canvas.resize(1200, 700);
    canvas.SetPaletteSideList(true);
    canvas.Present(SagaEditor::ParseBehaviorBlocksProjection(kProjection));
    canvas.show();
    QApplication::processEvents();
    const auto choose = [&canvas](const char* name)
    {
        auto* line = Find<QLineEdit>(canvas, QString::fromLatin1(name));
        EXPECT_NE(line, nullptr) << name;
        if (!line) return;
        QFocusEvent focus(QEvent::FocusIn);
        QApplication::sendEvent(line, &focus);
    };

    choose("saga.blocks.slot.Door/@fields/speed.0");
    auto* panel = Find<QFrame>(canvas, QStringLiteral("SagaBlocksValuePanel"));
    ASSERT_NE(panel, nullptr);
    EXPECT_TRUE(panel->isVisible());
    EXPECT_EQ(Find<QLabel>(*panel, QStringLiteral("SagaBlocksValueTitle"))->text(), QStringLiteral("Speed"));
    auto* box = Find<QDoubleSpinBox>(*panel, QStringLiteral("SagaBlocksValueBox"));
    auto* slider = Find<QSlider>(*panel, QStringLiteral("SagaBlocksValueSlider"));
    ASSERT_NE(box, nullptr);
    ASSERT_NE(slider, nullptr);
    EXPECT_DOUBLE_EQ(box->value(), 2.0);
    EXPECT_EQ(slider->maximum(), 10) << "a round number about twice the value, at least 10";

    box->setValue(4.0);
    EXPECT_EQ(Find<QLineEdit>(canvas, QStringLiteral("saga.blocks.slot.Door/@fields/speed.0"))->text(),
              QStringLiteral("4")) << "the block shows the new number at once";
    Q_EMIT box->editingFinished();
    QApplication::processEvents();
    ASSERT_EQ(applied.size(), 1u);
    EXPECT_EQ(applied.back().kind, "setSlot");
    EXPECT_EQ(applied.back().blockId, "Door/@fields/speed");
    EXPECT_EQ(applied.back().slot, 0);
    EXPECT_EQ(applied.back().value, "4");
    slider->setValue(7);
    QApplication::processEvents();
    ASSERT_EQ(applied.size(), 2u);
    EXPECT_EQ(applied.back().value, "7");

    Find<QToolButton>(*panel, QStringLiteral("SagaBlocksValueClose"))->click();
    EXPECT_FALSE(panel->isVisible());

    // A value written as C#, and a bare x, y or z, have no panel.
    choose("saga.blocks.slot.Door/OnUpdate/0.1");
    EXPECT_FALSE(panel->isVisible());
    choose("saga.blocks.slot.Door/OnUpdate/0.0");
    EXPECT_FALSE(panel->isVisible()) << "x measures nothing on its own";
    // Without the side list a number is edited where it stands.
    canvas.SetPaletteSideList(false);
    QApplication::processEvents();
    choose("saga.blocks.slot.Door/OnUpdate/0.0");
    EXPECT_FALSE(panel->isVisible());
}

TEST(BehaviorBlocksCanvasTests, AnAngleTurnsOnADialDrawnFromAboveOrOnTheScreen)
{
    (void)Application();
    constexpr const char* kFace = R"json({
      "documentId": "door", "documentVersion": 1, "sourceHash": "sha256:x",
      "behaviors": [{"type": "Door", "missingEvents": [], "variables": [], "events": [{
        "id": "Door/OnStart", "event": "OnStart", "label": "When the game starts", "kind": "event", "startLine": 3,
        "blocks": [{"id": "Door/OnStart/0", "templateId": "motion.face-direction", "category": "Motion",
          "label": "face direction {degrees} degrees", "code": "Self.Rotation = Self.Rotation with { Y = 90 };",
          "container": false, "bodies": [], "startLine": 5, "endLine": 5,
          "words": [{"t": "w", "x": "face direction"}, {"t": "slot", "x": "90", "slot": 0}, {"t": "w", "x": "degrees"}],
          "tokens": [{"t": "slot", "x": "", "slot": 0}],
          "slots": [{"name": "degrees", "kind": "Number", "value": "90", "editable": true}]}]}]}],
      "palette": [{"templateId": "motion.face-direction", "category": "Motion", "label": "face direction {degrees} degrees",
        "code": "Self.Rotation = Self.Rotation with {{ Y = {0} }};", "container": false, "bodies": 0,
        "description": "0 faces forward; the turn is around the up axis.",
        "slots": [{"name": "degrees", "kind": "Number", "default": "90"}],
        "words": [{"t": "w", "x": "face direction"}, {"t": "slot", "x": "", "slot": 0}], "tokens": []}]
    })json";
    SagaEditor::BehaviorBlocksCanvas canvas;
    std::vector<SagaEditor::BehaviorBlockOperation> applied;
    canvas.SetOperationHandler([&](const SagaEditor::BehaviorBlockOperation& operation)
    { applied.push_back(operation); return std::string{}; });
    canvas.SetTheme(SagaEditor::BlockTheme::SwissLabel);
    canvas.resize(1200, 700);
    canvas.SetPaletteSideList(true);
    canvas.Present(SagaEditor::ParseBehaviorBlocksProjection(kFace));
    canvas.show();
    QApplication::processEvents();
    auto* line = Find<QLineEdit>(canvas, QStringLiteral("saga.blocks.slot.Door/OnStart/0.0"));
    ASSERT_NE(line, nullptr);
    QFocusEvent focus(QEvent::FocusIn);
    QApplication::sendEvent(line, &focus);

    auto* panel = Find<QFrame>(canvas, QStringLiteral("SagaBlocksValuePanel"));
    ASSERT_NE(panel, nullptr);
    EXPECT_TRUE(panel->isVisible());
    EXPECT_EQ(Find<QLabel>(*panel, QStringLiteral("SagaBlocksValueTitle"))->text(), QStringLiteral("Face direction"));
    EXPECT_EQ(Find<QLabel>(*panel, QStringLiteral("SagaBlocksValueLabel"))->text(), QStringLiteral("Angle"));
    EXPECT_NE(Find<QWidget>(*panel, QStringLiteral("SagaBlocksValueDial")), nullptr);
    EXPECT_EQ(Find<QSlider>(*panel, QStringLiteral("SagaBlocksValueSlider")), nullptr) << "a turn has a dial, not a slider";
    EXPECT_TRUE(Find<QLabel>(*panel, QStringLiteral("SagaBlocksValueCaption"))->text().startsWith(
        QStringLiteral("Seen from above")));
    EXPECT_DOUBLE_EQ(Find<QDoubleSpinBox>(*panel, QStringLiteral("SagaBlocksValueBox"))->value(), 90.0);

    QToolButton* back = nullptr;
    for (auto* preset : panel->findChildren<QToolButton*>(QStringLiteral("SagaBlocksValuePreset")))
        if (preset->property("sagaPreset").toInt() == -90) back = preset;
    ASSERT_NE(back, nullptr);
    back->click();
    QApplication::processEvents();
    ASSERT_EQ(applied.size(), 1u);
    EXPECT_EQ(applied.back().kind, "setSlot");
    EXPECT_EQ(applied.back().value, "-90");
    EXPECT_EQ(line->text(), QStringLiteral("-90"));

    canvas.SetSceneTwoDimensional(true);
    EXPECT_TRUE(Find<QLabel>(*panel, QStringLiteral("SagaBlocksValueCaption"))->text().startsWith(
        QStringLiteral("As on the screen"))) << "a 2D scene turns on the screen";
}

TEST(BehaviorBlocksCanvasTests, TheValuePanelCanBeTurnedOff)
{
    (void)Application();
    SagaEditor::BehaviorBlocksCanvas canvas;
    canvas.SetTheme(SagaEditor::BlockTheme::SwissLabel);
    canvas.resize(1200, 700);
    canvas.SetPaletteSideList(true);
    canvas.Present(SagaEditor::ParseBehaviorBlocksProjection(kProjection));
    canvas.show();
    QApplication::processEvents();
    auto* line = Find<QLineEdit>(canvas, QStringLiteral("saga.blocks.slot.Door/@fields/speed.0"));
    ASSERT_NE(line, nullptr);
    QFocusEvent focus(QEvent::FocusIn);
    QApplication::sendEvent(line, &focus);
    auto* panel = Find<QFrame>(canvas, QStringLiteral("SagaBlocksValuePanel"));
    ASSERT_NE(panel, nullptr);
    EXPECT_TRUE(panel->isVisible());

    canvas.SetValuePanelEnabled(false);
    EXPECT_FALSE(panel->isVisible()) << "turning it off closes an open panel";
    QApplication::sendEvent(line, &focus);
    EXPECT_FALSE(panel->isVisible()) << "and a chosen number is typed where it stands";
    canvas.SetValuePanelEnabled(true);
    QApplication::sendEvent(line, &focus);
    EXPECT_TRUE(panel->isVisible());
}

namespace
{
// A "when Jump is pressed" block of the input family, whose other ways are
// held and released, and the palette's two blocks of that family.
constexpr const char* kFamilyProjection = R"json({
  "documentId": "lab", "documentVersion": 1, "sourceHash": "sha256:x",
  "behaviors": [{"type": "Lab", "missingEvents": [], "variables": [], "events": [{
    "id": "Lab/OnUpdate", "event": "OnUpdate", "label": "Every frame", "kind": "event", "startLine": 3, "blocks": [
      {"id": "Lab/OnUpdate/0", "templateId": "control.if-pressed", "category": "Control",
       "label": "when {action} is {~}", "code": "if (Input.IsPressed(\"Jump\")) ...", "container": true,
       "startLine": 5, "endLine": 7,
       "words": [{"t": "kw", "x": "when"}, {"t": "slot", "x": "Jump", "slot": 0}, {"t": "w", "x": "is"},
                 {"t": "choice", "x": "pressed"}],
       "tokens": [{"t": "kw", "x": "if"}],
       "slots": [{"name": "action", "kind": "Text", "value": "Jump", "editable": true}],
       "bodies": [{"key": "", "label": "", "id": "Lab/OnUpdate/0", "blocks": []}],
       "choices": [{"templateId": "control.if-pressed", "choice": "pressed"},
                   {"templateId": "control.if-held", "choice": "held"},
                   {"templateId": "control.if-released", "choice": "released"}]}]}]}],
  "palette": [
    {"templateId": "control.if-pressed", "category": "Control", "label": "when {action} is {~}",
     "code": "if (Input.IsPressed({0})) {}", "container": true, "bodies": 1,
     "slots": [{"name": "action", "kind": "Text", "default": "Jump"}],
     "words": [{"t": "kw", "x": "when"}, {"t": "slot", "x": "Jump", "slot": 0}, {"t": "w", "x": "is"},
               {"t": "choice", "x": "pressed"}],
     "tokens": [{"t": "kw", "x": "if"}], "family": "control.if-pressed", "choice": "pressed"},
    {"templateId": "control.if-held", "category": "Control", "label": "when {action} is {~}",
     "code": "if (Input.IsHeld({0})) {}", "container": true, "bodies": 1,
     "slots": [{"name": "action", "kind": "Text", "default": "Jump"}],
     "words": [{"t": "kw", "x": "when"}, {"t": "slot", "x": "Jump", "slot": 0}, {"t": "w", "x": "is"},
               {"t": "choice", "x": "held"}],
     "tokens": [{"t": "kw", "x": "if"}], "family": "control.if-pressed", "choice": "held"}]
})json";
} // namespace

TEST(BehaviorBlocksCanvasTests, OneBlockForOneJobPicksHowItWorksByItsWord)
{
    (void)Application();
    SagaEditor::BehaviorBlocksCanvas canvas;
    std::vector<SagaEditor::BehaviorBlockOperation> applied;
    canvas.SetOperationHandler([&](const SagaEditor::BehaviorBlockOperation& operation)
    { applied.push_back(operation); return std::string{}; });
    canvas.SetTheme(SagaEditor::BlockTheme::SwissLabel);
    canvas.Present(SagaEditor::ParseBehaviorBlocksProjection(kFamilyProjection));

    // The palette shows the family once; searching the other way finds it.
    EXPECT_NE(Find<QPushButton>(canvas, QStringLiteral("saga.blocks.palette.control.if-pressed")), nullptr);
    EXPECT_EQ(Find<QPushButton>(canvas, QStringLiteral("saga.blocks.palette.control.if-held")), nullptr);
    canvas.SetPaletteFilter(QStringLiteral("IsHeld"));
    EXPECT_NE(Find<QPushButton>(canvas, QStringLiteral("saga.blocks.palette.control.if-pressed")), nullptr);
    canvas.SetPaletteFilter({});

    EXPECT_TRUE(HasLabel(canvas, QStringLiteral("When"))) << "the block reads as a sentence";

    // On the block, the word opens the other ways, the chosen one ticked.
    QToolButton* pick = nullptr;
    for (auto* button : canvas.findChildren<QToolButton*>(QStringLiteral("saga.blocks.choice")))
        if (button->menu()) pick = button;
    ASSERT_NE(pick, nullptr);
    EXPECT_EQ(pick->text(), QStringLiteral("pressed \u25BE")) << "only the first word has a capital";
    const auto actions = pick->menu()->actions();
    ASSERT_EQ(actions.size(), 3);
    EXPECT_EQ(actions[1]->text(), QStringLiteral("held"));
    EXPECT_TRUE(actions[0]->isChecked());
    EXPECT_FALSE(actions[1]->isChecked());

    actions[1]->trigger();
    QCoreApplication::processEvents();
    ASSERT_EQ(applied.size(), 1u);
    EXPECT_EQ(applied[0].kind, "swap");
    EXPECT_EQ(applied[0].blockId, "Lab/OnUpdate/0");
    EXPECT_EQ(applied[0].templateId, "control.if-held");
}

TEST(BehaviorBlocksCanvasTests, KeyChoiceAndTypingBothEditTheExistingActionSlot)
{
    (void)Application();
    SagaEditor::BehaviorBlocksCanvas canvas;
    std::vector<SagaEditor::BehaviorBlockOperation> applied;
    canvas.SetOperationHandler([&](const SagaEditor::BehaviorBlockOperation& operation)
    { applied.push_back(operation); return std::string{}; });
    canvas.SetTheme(SagaEditor::BlockTheme::SwissLabel);
    canvas.Present(SagaEditor::ParseBehaviorBlocksProjection(kFamilyProjection));
    auto* line = Find<QLineEdit>(canvas, QStringLiteral("saga.blocks.slot.Lab/OnUpdate/0.0"));
    auto* picker = Find<QToolButton>(canvas, QStringLiteral("saga.blocks.keyPicker"));
    ASSERT_TRUE(line && picker && picker->menu());
    EXPECT_EQ(line->text(), QStringLiteral("Jump"));
    EXPECT_TRUE(line->toolTip().contains(QStringLiteral("Space")));
    for (auto* action : picker->menu()->actions())
        if (action->text() == QStringLiteral("W")) action->trigger();
    QCoreApplication::processEvents();
    ASSERT_EQ(applied.size(), 1U);
    EXPECT_EQ(applied[0].kind, "setSlot");
    EXPECT_EQ(applied[0].blockId, "Lab/OnUpdate/0");
    EXPECT_EQ(applied[0].slot, 0);
    EXPECT_EQ(applied[0].value, "W");
    line->setText(QStringLiteral("e"));
    Q_EMIT line->editingFinished();
    Q_EMIT line->editingFinished();
    QCoreApplication::processEvents();
    ASSERT_EQ(applied.size(), 2U);
    EXPECT_EQ(applied[1].value, "e");
    line->setText(QStringLiteral("Jump"));
    Q_EMIT line->editingFinished();
    QCoreApplication::processEvents();
    ASSERT_EQ(applied.size(), 3U);
    EXPECT_EQ(applied[2].value, "Jump");
}

TEST(BehaviorBlocksCanvasTests, ABlockWithTwoWordsToPickListsEachWordsOwnWays)
{
    (void)Application();
    SagaEditor::BehaviorBlocksCanvas canvas;
    std::vector<SagaEditor::BehaviorBlockOperation> applied;
    canvas.SetOperationHandler([&](const SagaEditor::BehaviorBlockOperation& operation)
    { applied.push_back(operation); return std::string{}; });
    canvas.SetTheme(SagaEditor::BlockTheme::SwissLabel);
    canvas.Present(SagaEditor::ParseBehaviorBlocksProjection(R"json({
  "documentId": "lab", "documentVersion": 1, "sourceHash": "sha256:x",
  "behaviors": [{"type": "Lab", "missingEvents": [], "variables": [], "events": [{
    "id": "Lab/OnUpdate", "event": "OnUpdate", "label": "Every frame", "kind": "event", "startLine": 3, "blocks": [
      {"id": "Lab/OnUpdate/0", "templateId": "motion.rise", "category": "Motion",
       "label": "move {~} {meters} meters {~}", "code": "Self.Position += Vector3.Up * 2;", "container": false,
       "startLine": 5, "endLine": 5,
       "words": [{"t": "w", "x": "move"}, {"t": "choice", "x": "up"}, {"t": "slot", "x": "2", "slot": 0},
                 {"t": "w", "x": "meters"}, {"t": "choice", "x": "once"}],
       "tokens": [{"t": "var", "x": "Self"}],
       "slots": [{"name": "meters", "kind": "Number", "value": "2", "editable": true}],
       "bodies": [],
       "choices": [{"templateId": "motion.step", "choice": "forward"},
                   {"templateId": "motion.rise", "choice": "up"},
                   {"templateId": "motion.lower", "choice": "down"},
                   {"templateId": "motion.rise", "choice": "once", "mark": 1},
                   {"templateId": "motion.rise-each-second", "choice": "each second", "mark": 1}]}]}]}],
  "palette": []
})json"));

    std::vector<QToolButton*> picks;
    for (auto* button : canvas.findChildren<QToolButton*>(QStringLiteral("saga.blocks.choice")))
        if (button->menu()) picks.push_back(button);
    ASSERT_EQ(picks.size(), 2u);
    std::sort(picks.begin(), picks.end(), [](QToolButton* a, QToolButton* b) { return a->x() < b->x(); });
    // Which way: three ways, up ticked.
    const auto ways = picks[0]->menu()->actions();
    ASSERT_EQ(ways.size(), 3);
    EXPECT_EQ(ways[1]->text(), QStringLiteral("up"));
    EXPECT_TRUE(ways[1]->isChecked());
    // How often: once ticked, each second picks the block that moves each second.
    const auto often = picks[1]->menu()->actions();
    ASSERT_EQ(often.size(), 2);
    EXPECT_EQ(often[0]->text(), QStringLiteral("once"));
    EXPECT_TRUE(often[0]->isChecked());
    often[1]->trigger();
    for (int i = 0; i < 3; ++i) QCoreApplication::processEvents();
    ASSERT_EQ(applied.size(), 1u);
    EXPECT_EQ(applied[0].kind, "swap");
    EXPECT_EQ(applied[0].templateId, "motion.rise-each-second");
}

TEST(BehaviorBlocksCanvasTests, AValueBoxReadsAsItsValueBlockUntilItIsEdited)
{
    (void)Application();
    std::string projection(kFamilyProjection);
    // The action box holds Self.Position.Y, which reads as "my height position".
    const std::string plain = R"({"name": "action", "kind": "Text", "value": "Jump", "editable": true})";
    const auto at = projection.find(plain);
    ASSERT_NE(at, std::string::npos);
    projection.replace(at, plain.size(),
        R"({"name": "action", "kind": "Expression", "value": "Self.Position.Y", "editable": true,)"
        R"( "block": {"templateId": "value.my-y", "condition": false,)"
        R"( "words": [{"t": "w", "x": "my"}, {"t": "choice", "x": "height"}, {"t": "w", "x": "position"}],)"
        R"( "choices": [{"templateId": "value.my-y", "choice": "height", "code": "Self.Position.Y"},)"
        R"( {"templateId": "value.my-x", "choice": "side", "code": "Self.Position.X"}]}})");
    SagaEditor::BehaviorBlocksCanvas canvas;
    std::vector<SagaEditor::BehaviorBlockOperation> applied;
    canvas.SetOperationHandler([&](const SagaEditor::BehaviorBlockOperation& operation)
    { applied.push_back(operation); return std::string{}; });
    canvas.SetTheme(SagaEditor::BlockTheme::SwissLabel);
    canvas.Present(SagaEditor::ParseBehaviorBlocksProjection(projection));
    canvas.show();

    // Its family's other words are in a list beside it, the picked one ticked.
    auto* pick = Find<QToolButton>(canvas, QStringLiteral("saga.blocks.value.choice"));
    ASSERT_NE(pick, nullptr);
    ASSERT_NE(pick->menu(), nullptr);
    ASSERT_EQ(pick->menu()->actions().size(), 2);
    EXPECT_TRUE(pick->menu()->actions()[0]->isChecked());
    EXPECT_EQ(pick->menu()->actions()[1]->text(), QStringLiteral("side"));
    pick->menu()->actions()[1]->trigger();
    QCoreApplication::processEvents();
    ASSERT_EQ(applied.size(), 1u);
    EXPECT_EQ(applied[0].value, "Self.Position.X");
    canvas.hide();
    canvas.Present(SagaEditor::ParseBehaviorBlocksProjection(projection));
    canvas.show();

    auto* value = Find<QToolButton>(canvas, QStringLiteral("saga.blocks.value"));
    ASSERT_NE(value, nullptr);
    EXPECT_EQ(value->text(), QStringLiteral("my height position"));
    EXPECT_TRUE(value->toolTip().contains(QStringLiteral("Self.Position.Y")));
    auto* line = Find<QLineEdit>(canvas, QStringLiteral("saga.blocks.slot.Lab/OnUpdate/0.0"));
    ASSERT_NE(line, nullptr);
    EXPECT_FALSE(line->isVisible()) << "the C# waits behind the value block";
    value->click();
    EXPECT_TRUE(line->isVisible()) << "choosing the value block opens its C#";
    EXPECT_FALSE(value->isVisible());
    EXPECT_EQ(line->text(), QStringLiteral("Self.Position.Y"));
}

TEST(BehaviorBlocksCanvasTests, AValueBoxOffersValueBlocksInItsMenu)
{
    (void)Application();
    std::string projection(kProjection);
    // The projection offers a value and a condition.
    const auto end = projection.rfind('}');
    projection.insert(end, R"json(, "values": [
      {"templateId": "value.my-y", "category": "Detect", "label": "my height position", "code": "Self.Position.Y",
       "condition": false, "words": [{"t": "w", "x": "my height position"}]},
      {"templateId": "value.pressed", "category": "Control", "label": "{action} is pressed",
       "code": "Input.IsPressed(\"Jump\")", "condition": true,
       "words": [{"t": "value", "x": "Jump"}, {"t": "w", "x": "is pressed"}]}])json");
    SagaEditor::BehaviorBlocksCanvas canvas;
    std::vector<SagaEditor::BehaviorBlockOperation> applied;
    canvas.SetOperationHandler([&](const SagaEditor::BehaviorBlockOperation& operation)
    { applied.push_back(operation); return std::string{}; });
    canvas.SetTheme(SagaEditor::BlockTheme::SwissLabel);
    canvas.Present(SagaEditor::ParseBehaviorBlocksProjection(projection));

    // The if's condition box offers the condition first.
    auto* condition = Find<QLineEdit>(canvas, QStringLiteral("saga.blocks.slot.Door/OnUpdate/2.0"));
    ASSERT_NE(condition, nullptr);
    EXPECT_TRUE(condition->toolTip().contains(QStringLiteral("value block")));
    Q_EMIT condition->customContextMenuRequested(QPoint(2, 2));
    QMenu* values = nullptr;
    for (auto* widget : QApplication::topLevelWidgets())
        if (auto* found = widget->findChild<QMenu*>(QStringLiteral("saga.blocks.values"))) values = found;
    ASSERT_NE(values, nullptr);
    ASSERT_EQ(values->actions().size(), 2);
    EXPECT_EQ(values->actions()[0]->text(), QStringLiteral("[Jump] is pressed"));
    EXPECT_EQ(values->actions()[1]->text(), QStringLiteral("my height position"));
    values->actions()[0]->trigger();
    QCoreApplication::processEvents();
    ASSERT_EQ(applied.size(), 1u);
    EXPECT_EQ(applied[0].kind, "setSlot");
    EXPECT_EQ(applied[0].value, "Input.IsPressed(\"Jump\")");
    values->parentWidget()->close();
}

TEST(BehaviorBlocksCanvasTests, AValueBlockDraggedFromThePaletteFillsAValueBox)
{
    (void)Application();
    std::string projection(kProjection);
    const auto end = projection.rfind('}');
    projection.insert(end, R"json(, "values": [
      {"templateId": "value.pressed", "category": "Control", "label": "{action} is pressed",
       "code": "Input.IsPressed(\"Jump\")", "condition": true,
       "words": [{"t": "value", "x": "Jump"}, {"t": "w", "x": "is pressed"}]}])json");
    SagaEditor::BehaviorBlocksCanvas canvas;
    std::vector<SagaEditor::BehaviorBlockOperation> applied;
    canvas.SetOperationHandler([&](const SagaEditor::BehaviorBlockOperation& operation)
    { applied.push_back(operation); return std::string{}; });
    canvas.SetTheme(SagaEditor::BlockTheme::SwissLabel);
    canvas.Present(SagaEditor::ParseBehaviorBlocksProjection(projection));

    // The palette lists the value block under the blocks, ready to drag.
    auto* pill = Find<QLabel>(canvas, QStringLiteral("saga.blocks.palette.value.value.pressed"));
    ASSERT_NE(pill, nullptr);
    EXPECT_EQ(pill->text(), QStringLiteral("[Jump] is pressed"));
    EXPECT_TRUE(pill->toolTip().contains(QStringLiteral("Input.IsPressed")));

    auto* condition = Find<QLineEdit>(canvas, QStringLiteral("saga.blocks.slot.Door/OnUpdate/2.0"));
    ASSERT_NE(condition, nullptr);
    auto* box = condition->parentWidget();
    ASSERT_TRUE(box->acceptDrops());

    // A block from the palette is not a value: the box leaves it to the block
    // around it, and does not light up.
    const auto resting = box->styleSheet();
    QMimeData block;
    block.setData(QStringLiteral("application/x-saga-block-template"), QByteArray("game.say"));
    QDragEnterEvent passed(QPoint(2, 2), Qt::CopyAction, &block, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(box, &passed);
    EXPECT_EQ(box->styleSheet(), resting);

    // A value block dropped on the box, or on its typing box, fills it.
    QMimeData value;
    value.setData(QStringLiteral("application/x-saga-value-block"), QByteArray("Input.IsPressed(\"Jump\")"));
    QDragEnterEvent enter(QPoint(2, 2), Qt::CopyAction, &value, Qt::LeftButton, Qt::NoModifier);
    enter.ignore();
    QCoreApplication::sendEvent(condition, &enter);
    EXPECT_TRUE(enter.isAccepted());
    EXPECT_TRUE(box->styleSheet().contains(QStringLiteral("dashed")));
    QDropEvent drop(QPointF(2, 2), Qt::CopyAction, &value, Qt::LeftButton, Qt::NoModifier);
    drop.ignore();
    QCoreApplication::sendEvent(box, &drop);
    EXPECT_TRUE(drop.isAccepted());
    EXPECT_EQ(box->styleSheet(), resting);
    for (int i = 0; i < 3; ++i) QCoreApplication::processEvents();
    ASSERT_EQ(applied.size(), 1u);
    EXPECT_EQ(applied[0].kind, "setSlot");
    EXPECT_EQ(applied[0].blockId, "Door/OnUpdate/2");
    EXPECT_EQ(applied[0].slot, 0);
    EXPECT_EQ(applied[0].value, "Input.IsPressed(\"Jump\")");
}

TEST(BehaviorBlocksCanvasTests, ATextInsideAValueBlockIsTypedInPlace)
{
    (void)Application();
    std::string projection(kFamilyProjection);
    // The action box holds DistanceTo("Player"), which reads as "distance to [Player]".
    const std::string plain = R"({"name": "action", "kind": "Text", "value": "Jump", "editable": true})";
    const auto at = projection.find(plain);
    ASSERT_NE(at, std::string::npos);
    projection.replace(at, plain.size(),
        R"json({"name": "action", "kind": "Expression", "value": "DistanceTo(\"Player\")", "editable": true,
          "block": {"templateId": "value.distance", "condition": false,
            "words": [{"t": "w", "x": "distance to"}, {"t": "value", "x": "Player"}], "choices": [],
            "values": [{"start": 11, "length": 8, "kind": "Text"}]}})json");
    SagaEditor::BehaviorBlocksCanvas canvas;
    std::vector<SagaEditor::BehaviorBlockOperation> applied;
    canvas.SetOperationHandler([&](const SagaEditor::BehaviorBlockOperation& operation)
    { applied.push_back(operation); return std::string{}; });
    canvas.SetTheme(SagaEditor::BlockTheme::SwissLabel);
    canvas.Present(SagaEditor::ParseBehaviorBlocksProjection(projection));
    canvas.show();

    auto* inner = Find<QLineEdit>(canvas, QStringLiteral("saga.blocks.value.part"));
    ASSERT_NE(inner, nullptr);
    EXPECT_EQ(inner->text(), QStringLiteral("Player"));
    inner->setText(QStringLiteral("Big \"Coin\""));
    Q_EMIT inner->editingFinished();
    QCoreApplication::processEvents();
    ASSERT_EQ(applied.size(), 1u);
    EXPECT_EQ(applied[0].kind, "setSlot");
    EXPECT_EQ(applied[0].value, "DistanceTo(\"Big \\\"Coin\\\"\")") << "only the text changed, written as C# text";
}

TEST(BehaviorBlocksCanvasTests, TheListDrawsContainersWithTheirMouthsAndKeepsEveryBlockInItsWidth)
{
    (void)Application();
    SagaEditor::BehaviorBlocksCanvas canvas;
    canvas.SetTheme(SagaEditor::BlockTheme::CodeLine);
    canvas.Present(SagaEditor::ParseBehaviorBlocksProjection(kProjection));
    canvas.SetPaletteSideList(true);
    canvas.resize(900, 500);
    canvas.show();

    for (const char* category : {"Control", "Motion", "Looks"})
    {
        canvas.SetPaletteCategory(category);
        QCoreApplication::processEvents();
        auto* palette = Find<QWidget>(canvas, QStringLiteral("SagaBlocksPalette"));
        ASSERT_NE(palette, nullptr);
        for (auto* block : palette->findChildren<QPushButton*>())
        {
            if (!block->isVisibleTo(&canvas)) continue;
            EXPECT_LE(block->geometry().right(), palette->parentWidget()->width())
                << block->objectName().toStdString() << " runs past the list";
        }
    }

    canvas.SetPaletteCategory("Control");
    QCoreApplication::processEvents();
    auto* ifElse = Find<QPushButton>(canvas, QStringLiteral("saga.blocks.palette.control.if-else"));
    ASSERT_NE(ifElse, nullptr);
    EXPECT_EQ(ifElse->property("mouths").toInt(), 2) << "an if with an otherwise shows both places for blocks";
    canvas.SetPaletteCategory("Motion");
    QCoreApplication::processEvents();
    auto* rotate = Find<QPushButton>(canvas, QStringLiteral("saga.blocks.palette.motion.rotate"));
    ASSERT_NE(rotate, nullptr);
    EXPECT_FALSE(rotate->property("mouths").isValid()) << "a plain block has no mouth";
}

TEST(BehaviorBlocksCanvasTests, TheCanvasZoomsAndMovesWhenItsEmptyPartIsDragged)
{
    (void)Application();
    SagaEditor::BehaviorBlocksCanvas canvas;
    canvas.SetTheme(SagaEditor::BlockTheme::CodeLine);
    canvas.Present(SagaEditor::ParseBehaviorBlocksProjection(kProjection));
    canvas.resize(900, 420);
    canvas.show();
    QCoreApplication::processEvents();

    const auto blockFont = [&canvas]
    {
        for (auto* label : Find<QWidget>(canvas, QStringLiteral("SagaBlocksEvents"))->findChildren<QLabel*>())
            if (label->text() == QStringLiteral("Turn by")) return label->font().pixelSize();
        return 0;
    };
    const int ownSize = blockFont();
    ASSERT_GT(ownSize, 0);
    auto* zoomOut = Find<QToolButton>(canvas, QStringLiteral("saga.blocks.zoom-out"));
    auto* zoomReset = Find<QToolButton>(canvas, QStringLiteral("saga.blocks.zoom-reset"));
    ASSERT_NE(zoomOut, nullptr);
    ASSERT_NE(zoomReset, nullptr);
    for (int step = 0; step < 3; ++step) zoomOut->click();
    QCoreApplication::processEvents();
    EXPECT_DOUBLE_EQ(canvas.Zoom(), 0.7);
    EXPECT_EQ(zoomReset->text(), QStringLiteral("70%"));
    EXPECT_LT(blockFont(), ownSize) << "the blocks get smaller";
    canvas.SetZoom(9.0);
    EXPECT_DOUBLE_EQ(canvas.Zoom(), 1.5) << "no larger than half again";
    zoomReset->click();
    EXPECT_DOUBLE_EQ(canvas.Zoom(), 1.0);
    QCoreApplication::processEvents();
    EXPECT_EQ(blockFont(), ownSize);
    QCoreApplication::processEvents();

    // There is room past the last block, and dragging the empty canvas scrolls to it.
    auto* events = Find<QWidget>(canvas, QStringLiteral("SagaBlocksEvents"));
    ASSERT_NE(events, nullptr);
    auto* scroll = qobject_cast<QAbstractScrollArea*>(events->parentWidget()->parentWidget());
    ASSERT_NE(scroll, nullptr);
    ASSERT_GT(scroll->verticalScrollBar()->maximum(), 60);
    const int before = scroll->verticalScrollBar()->value();
    const QPointF start(events->width() - 20.0, 10.0);
    const auto global = events->mapToGlobal(start);
    QMouseEvent press(QEvent::MouseButtonPress, start, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(events, &press);
    QMouseEvent move(QEvent::MouseMove, start - QPointF(0, 60), global - QPointF(0, 60), Qt::NoButton,
        Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(events, &move);
    QMouseEvent release(QEvent::MouseButtonRelease, start - QPointF(0, 60), global - QPointF(0, 60),
        Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QCoreApplication::sendEvent(events, &release);
    EXPECT_EQ(scroll->verticalScrollBar()->value(), before + 60) << "the view follows the hand";
}

TEST(BehaviorBlocksCanvasTests, BlocksWithNoEventWaitOnTheCanvasAndABlockLetGoThereStartsAStack)
{
    (void)Application();
    std::string projection = kProjection;
    const std::string loose = R"json("loose": [{"id": "Door/@loose/2", "number": 2, "startLine": 18, "endLine": 19,
      "blocks": [{"id": "Door/@loose/2/0", "templateId": "motion.rotate", "category": "Motion",
        "label": "turn by {x} {y} {z}", "code": "Self.Rotate(0, 45, 0);", "container": false, "bodies": [],
        "startLine": 19, "endLine": 19,
        "words": [{"t": "w", "x": "turn by"}, {"t": "slot", "x": "0", "slot": 0}, {"t": "slot", "x": "45", "slot": 1},
                  {"t": "slot", "x": "0", "slot": 2}],
        "tokens": [{"t": "fn", "x": "Rotate"}],
        "slots": [{"name": "x", "kind": "Number", "value": "0", "editable": true},
                  {"name": "y", "kind": "Number", "value": "45", "editable": true},
                  {"name": "z", "kind": "Number", "value": "0", "editable": true}]}]}],)json";
    const std::string anchor = R"("missingEvents": ["OnStart"],)";
    projection.insert(projection.find(anchor) + anchor.size(), loose);

    SagaEditor::BehaviorBlocksCanvas canvas;
    std::vector<SagaEditor::BehaviorBlockOperation> applied;
    canvas.SetOperationHandler([&](const SagaEditor::BehaviorBlockOperation& operation)
    { applied.push_back(operation); return std::string{}; });
    canvas.SetTheme(SagaEditor::BlockTheme::CodeLine);
    canvas.Present(SagaEditor::ParseBehaviorBlocksProjection(projection));
    canvas.resize(1000, 600);
    canvas.show();
    QCoreApplication::processEvents();

    auto* stack = Find<QWidget>(canvas, QStringLiteral("saga.blocks.loose.Door/@loose/2"));
    ASSERT_NE(stack, nullptr) << "a stack with no event is drawn on the canvas";
    EXPECT_NE(stack->findChild<QLabel*>(QStringLiteral("SagaBlocksLooseCaption")), nullptr)
        << "it says why it does not run";
    EXPECT_EQ(stack->findChildren<QFrame*>(QStringLiteral("SagaBlock")).size(), 1u);
    for (auto* box : stack->findChildren<QLineEdit*>())
        EXPECT_TRUE(box->isReadOnly() || !box->isEnabled()) << "its values change once it is under an event";

    auto* events = Find<QWidget>(canvas, QStringLiteral("SagaBlocksEvents"));
    ASSERT_NE(events, nullptr);
    const auto dropOnCanvas = [events](const char* type, const QByteArray& data, QPoint at)
    {
        QMimeData mime;
        mime.setData(QString::fromLatin1(type), data);
        QDragEnterEvent enter(at, Qt::CopyAction | Qt::MoveAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(events, &enter);
        QDropEvent drop(QPointF(at), Qt::CopyAction | Qt::MoveAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(events, &drop);
        QCoreApplication::processEvents();
        return drop.isAccepted();
    };
    const QPoint empty(events->width() - 120, events->height() - 120);
    EXPECT_TRUE(dropOnCanvas("application/x-saga-block-template", "motion.rotate", empty));
    ASSERT_FALSE(applied.empty());
    EXPECT_EQ(applied.back().kind, "insert");
    EXPECT_EQ(applied.back().parentId, "Door/@loose/+") << "a palette block let go there starts a stack";
    ASSERT_TRUE(canvas.StackPositions().contains("Door/@loose/3"));
    EXPECT_EQ(canvas.StackPositions().at("Door/@loose/3"), empty) << "the new stack waits where it was let go";

    EXPECT_TRUE(dropOnCanvas("application/x-saga-block-id", "Door/OnUpdate/0", empty - QPoint(40, 40)));
    EXPECT_EQ(applied.back().kind, "move");
    EXPECT_EQ(applied.back().blockId, "Door/OnUpdate/0");
    EXPECT_EQ(applied.back().parentId, "Door/@loose/+") << "an event's block let go there leaves its event";
}

TEST(BehaviorBlocksCanvasTests, ABinBesideAListedScriptTakesItOffTheObject)
{
    (void)Application();
    SagaEditor::BehaviorBlocksCanvas canvas;
    canvas.Present(SagaEditor::ParseBehaviorBlocksProjection(kProjection));
    std::vector<std::size_t> removed;
    canvas.SetObjectScripts({"Door", "DoorSound"}, 0, [](std::size_t) {},
        [&removed](std::size_t index) { removed.push_back(index); return std::string{}; });
    auto* bin = Find<QToolButton>(canvas, QStringLiteral("saga.blocks.object-script.1.remove"));
    ASSERT_NE(bin, nullptr) << "each listed script has a bin";
    bin->click();
    QCoreApplication::processEvents();
    ASSERT_EQ(removed.size(), 1u);
    EXPECT_EQ(removed.front(), 1u);

    canvas.SetObjectScripts({"Door", "DoorSound"}, 0, [](std::size_t) {});
    EXPECT_EQ(Find<QToolButton>(canvas, QStringLiteral("saga.blocks.object-script.1.remove")), nullptr)
        << "with nothing to take a script off, there is no bin";
}

TEST(BehaviorBlocksCanvasTests, AVariableForEveryPlayerIsAGameNumberEveryBehaviorLists)
{
    (void)Application();
    SagaEditor::BehaviorBlocksCanvas canvas;
    canvas.Present(SagaEditor::ParseBehaviorBlocksProjection(kProjection));
    EXPECT_TRUE(Frames(canvas, "SagaGameNumber").empty()) << "Door uses no game number";
    canvas.SetGameNumbers({"score"});
    ASSERT_EQ(Frames(canvas, "SagaGameNumber").size(), 1u) << "the numbers the game starts are listed too";
    EXPECT_EQ(Frames(canvas, "SagaGameNumber").front()->property("gameNumber").toString(), QStringLiteral("score"));

    std::vector<std::string> made;
    canvas.SetGameNumberMaker([&made](const std::string& name) { made.push_back(name); return std::string{}; });
    auto* name = Find<QLineEdit>(canvas, QStringLiteral("SagaBlocksVariableName"));
    auto* kind = Find<QComboBox>(canvas, QStringLiteral("saga.blocks.variable-kind.Door"));
    auto* owner = Find<QComboBox>(canvas, QStringLiteral("saga.blocks.variable-owner.Door"));
    ASSERT_NE(name, nullptr);
    ASSERT_NE(kind, nullptr);
    ASSERT_NE(owner, nullptr) << "a new variable is for this object or for every player";
    QPushButton* add = nullptr;
    for (auto* button : canvas.findChildren<QPushButton*>())
        if (button->property("action").toString() == QStringLiteral("saga.blocks.variable-add.Door")) add = button;
    ASSERT_NE(add, nullptr);

    owner->setCurrentIndex(1);
    kind->setCurrentIndex(1);
    name->setText(QStringLiteral("title"));
    add->click();
    QCoreApplication::processEvents();
    EXPECT_TRUE(made.empty()) << "every player shares numbers only";

    kind->setCurrentIndex(0);
    name->setText(QStringLiteral("laps"));
    add->click();
    QCoreApplication::processEvents();
    ASSERT_EQ(made.size(), 1u);
    EXPECT_EQ(made.front(), "laps");
}

TEST(BehaviorBlocksCanvasTests, AStackLetGoOutsideTheCanvasIsCopiedAndStaysPut)
{
    (void)Application();
    SagaEditor::BehaviorBlocksCanvas canvas;
    canvas.resize(900, 600);
    canvas.Present(SagaEditor::ParseBehaviorBlocksProjection(kProjection));
    canvas.show();
    QCoreApplication::processEvents();
    std::vector<std::pair<std::string, std::string>> copied;
    canvas.SetStackLetGoOutside([&copied](QPoint, const std::string& event, const std::string& code)
    {
        copied.emplace_back(event, code);
        return std::string("Copied the blocks to Coin.");
    });
    auto hats = Frames(canvas, "SagaBlockHat");
    ASSERT_EQ(hats.size(), 1u);
    auto* hat = hats.front();
    auto* section = hat->parentWidget();
    const auto before = section->pos();
    const auto drag = [&](QPoint to)
    {
        const QPointF start(10, 10);
        const auto global = hat->mapToGlobal(start);
        QMouseEvent press(QEvent::MouseButtonPress, start, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(hat, &press);
        const QPointF local = hat->mapFromGlobal(QPointF(to));
        QMouseEvent move(QEvent::MouseMove, local, QPointF(to), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(hat, &move);
        QCursor::setPos(to);
        QMouseEvent release(QEvent::MouseButtonRelease, local, QPointF(to), Qt::LeftButton, Qt::NoButton,
            Qt::NoModifier);
        QCoreApplication::sendEvent(hat, &release);
        QCoreApplication::processEvents();
    };

    drag(canvas.mapToGlobal(QPoint(canvas.width() + 300, 40)));
    ASSERT_EQ(copied.size(), 1u) << "let go outside the canvas, the stack is offered for copying";
    EXPECT_EQ(copied.front().first, "OnUpdate");
    EXPECT_NE(copied.front().second.find("Self.Rotate(0, 90 * deltaTime, 0);"), std::string::npos);
    EXPECT_EQ(section->pos(), before) << "the stack goes back where it was";

    drag(canvas.mapToGlobal(QPoint(300, 300)));
    EXPECT_EQ(copied.size(), 1u) << "moved within the canvas, it only moves";
    EXPECT_NE(section->pos(), before);
}

TEST(BehaviorBlocksCanvasTests, AnEyeBesideANumberShowsItWhilePlaying)
{
    (void)Application();
    SagaEditor::BehaviorBlocksCanvas canvas;
    canvas.Present(SagaEditor::ParseBehaviorBlocksProjection(kProjection));
    canvas.SetGameNumbers({"score"});
    EXPECT_EQ(Find<QToolButton>(canvas, QStringLiteral("saga.blocks.watch.Door/speed")), nullptr)
        << "no eyes while nothing can show a value";

    std::vector<SagaEditor::BehaviorBlocksCanvas::Watch> asked;
    canvas.SetWatcher([&asked](const SagaEditor::BehaviorBlocksCanvas::Watch& watch)
    {
        asked.push_back(watch);
        return std::string{};
    });
    auto* speed = Find<QToolButton>(canvas, QStringLiteral("saga.blocks.watch.Door/speed"));
    auto* score = Find<QToolButton>(canvas, QStringLiteral("saga.blocks.watch.@game/score"));
    ASSERT_NE(speed, nullptr) << "a number variable has an eye";
    ASSERT_NE(score, nullptr) << "so has a game number";
    EXPECT_FALSE(speed->isChecked());
    speed->click();
    QCoreApplication::processEvents();
    ASSERT_EQ(asked.size(), 1u);
    EXPECT_EQ(asked.front().type, "Door");
    EXPECT_EQ(asked.front().name, "speed");
    EXPECT_FALSE(asked.front().gameNumber);
    EXPECT_TRUE(asked.front().show);

    canvas.SetWatched({"@game/score"});
    score = Find<QToolButton>(canvas, QStringLiteral("saga.blocks.watch.@game/score"));
    ASSERT_NE(score, nullptr);
    EXPECT_TRUE(score->isChecked()) << "a value on the panel has its eye open";
    score->click();
    QCoreApplication::processEvents();
    ASSERT_EQ(asked.size(), 2u);
    EXPECT_TRUE(asked.back().gameNumber);
    EXPECT_FALSE(asked.back().show) << "an open eye takes it off";
}

TEST(BehaviorBlocksCanvasTests, TheSameBlocksAgainLeaveTheCanvasAsItIsAndOnlyAChangedStackIsBuiltAgain)
{
    (void)Application();
    std::string projection = kProjection;
    const std::string events = R"("events": [)";
    projection.insert(projection.find(events) + events.size(),
        R"({"id": "Door/OnStart", "event": "OnStart", "label": "When the game starts", "kind": "event",)"
        R"( "startLine": 20, "blocks": []},)");
    SagaEditor::BehaviorBlocksCanvas canvas;
    std::vector<std::uint32_t> shown;
    canvas.SetLineActivated([&shown](std::uint32_t line) { shown.push_back(line); });
    canvas.resize(900, 600);
    canvas.Present(SagaEditor::ParseBehaviorBlocksProjection(projection));
    canvas.show();
    QCoreApplication::processEvents();
    const auto stack = [&canvas](const char* id)
    { return Find<QWidget>(canvas, QStringLiteral("saga.blocks.event.%1").arg(QString::fromLatin1(id))); };
    auto* start = stack("Door/OnStart");
    auto* update = stack("Door/OnUpdate");
    ASSERT_NE(start, nullptr);
    ASSERT_NE(update, nullptr);
    auto* palette = Find<QWidget>(canvas, QStringLiteral("saga.blocks.palette.motion.rotate"));

    // The scene or the language service changed, the C# did not.
    canvas.Present(SagaEditor::ParseBehaviorBlocksProjection(projection));
    QCoreApplication::processEvents();
    EXPECT_EQ(stack("Door/OnStart"), start) << "nothing is built again";
    EXPECT_EQ(stack("Door/OnUpdate"), update);
    if (palette) EXPECT_EQ(Find<QWidget>(canvas, QStringLiteral("saga.blocks.palette.motion.rotate")), palette)
        << "nor is the palette";

    // Lines moved down the file: the stacks stay, and still show their own lines.
    auto moved = projection;
    const std::string line = R"("kind": "event", "startLine": 5,)";
    ASSERT_NE(moved.find(line), std::string::npos);
    moved.replace(moved.find(line), line.size(), R"("kind": "event", "startLine": 6,)");
    canvas.Present(SagaEditor::ParseBehaviorBlocksProjection(moved));
    QCoreApplication::processEvents();
    ASSERT_EQ(stack("Door/OnUpdate"), update);
    auto* hat = update->findChild<QFrame*>(QStringLiteral("SagaBlockHat"));
    ASSERT_NE(hat, nullptr);
    QMouseEvent twice(QEvent::MouseButtonDblClick, QPointF(8, 8), hat->mapToGlobal(QPointF(8, 8)), Qt::LeftButton,
        Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(hat, &twice);
    ASSERT_EQ(shown.size(), 1u);
    EXPECT_EQ(shown.back(), 6u) << "the line is the one the C# has now";

    // One value changed: only its stack is built again.
    auto changed = moved;
    const std::string value = R"("name": "x", "kind": "Number", "value": "0")";
    changed.replace(changed.find(value), value.size(), R"("name": "x", "kind": "Number", "value": "3")");
    canvas.Present(SagaEditor::ParseBehaviorBlocksProjection(changed));
    QCoreApplication::processEvents();
    EXPECT_EQ(stack("Door/OnStart"), start) << "the stack that did not change stays";
    EXPECT_NE(stack("Door/OnUpdate"), update) << "the stack that changed is built again";
    auto* box = Find<QLineEdit>(canvas, QStringLiteral("saga.blocks.slot.Door/OnUpdate/0.0"));
    ASSERT_NE(box, nullptr);
    EXPECT_EQ(box->text(), QStringLiteral("3"));
}

TEST(BehaviorBlocksCanvasTests, ABlockLandsWhereItsPictureIsLetGoAndAnEventsHatStartsItsStackThere)
{
    (void)Application();
    SagaEditor::BehaviorBlocksCanvas canvas;
    std::vector<SagaEditor::BehaviorBlockOperation> applied;
    canvas.SetOperationHandler([&](const SagaEditor::BehaviorBlockOperation& operation)
    { applied.push_back(operation); return std::string{}; });
    canvas.Present(SagaEditor::ParseBehaviorBlocksProjection(kProjection));
    canvas.resize(1000, 600);
    canvas.show();
    QCoreApplication::processEvents();
    auto* events = Find<QWidget>(canvas, QStringLiteral("SagaBlocksEvents"));
    ASSERT_NE(events, nullptr);
    const auto drop = [events](const char* type, const QByteArray& data, QPoint at, QPoint hold)
    {
        QMimeData mime;
        mime.setData(QString::fromLatin1(type), data);
        mime.setData(QStringLiteral("application/x-saga-block-hold"),
            QByteArray::number(hold.x()) + ',' + QByteArray::number(hold.y()));
        mime.setData(QStringLiteral("application/x-saga-block-picture"), "140,30");
        QDragEnterEvent enter(at, Qt::CopyAction | Qt::MoveAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(events, &enter);
        QDragMoveEvent move(at, Qt::CopyAction | Qt::MoveAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(events, &move);
        QDropEvent let(QPointF(at), Qt::CopyAction | Qt::MoveAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(events, &let);
        QCoreApplication::processEvents();
        return let.isAccepted();
    };
    const QPoint empty(events->width() - 200, events->height() - 120);
    EXPECT_TRUE(drop("application/x-saga-block-template", "motion.rotate", empty, QPoint(30, 8)));
    ASSERT_FALSE(applied.empty());
    EXPECT_EQ(applied.back().parentId, "Door/@loose/+");
    ASSERT_TRUE(canvas.StackPositions().contains("Door/@loose/1"));
    EXPECT_EQ(canvas.StackPositions().at("Door/@loose/1"), empty - QPoint(30, 8))
        << "held 30 to the right of its corner, the block's corner lands 30 to the left of the pointer";

    EXPECT_TRUE(drop("application/x-saga-block-event", "Door\nOnStart", empty - QPoint(300, 0), QPoint(10, 10)))
        << "an event's hat from the palette can be let go on the empty canvas";
    EXPECT_EQ(applied.back().kind, "addEvent");
    EXPECT_EQ(applied.back().typeName, "Door");
    EXPECT_EQ(applied.back().event, "OnStart");
    ASSERT_TRUE(canvas.StackPositions().contains("Door/OnStart"));
    EXPECT_EQ(canvas.StackPositions().at("Door/OnStart"), empty - QPoint(310, 10)) << "its stack starts there";

    auto* hat = Find<QPushButton>(canvas, QStringLiteral("saga.blocks.palette.event.Door.OnStart"));
    ASSERT_NE(hat, nullptr);
    EXPECT_TRUE(hat->toolTip().contains(QStringLiteral("drag it onto the canvas")));
}

TEST(BehaviorBlocksCanvasTests, TheWheelZoomsAPictureAtOnceAndBuildsTheBlocksOnceItRests)
{
    (void)Application();
    SagaEditor::BehaviorBlocksCanvas canvas;
    canvas.SetTheme(SagaEditor::BlockTheme::CodeLine);
    canvas.Present(SagaEditor::ParseBehaviorBlocksProjection(kProjection));
    canvas.resize(900, 420);
    canvas.show();
    QCoreApplication::processEvents();
    const auto blockFont = [&canvas]
    {
        for (auto* label : Find<QWidget>(canvas, QStringLiteral("SagaBlocksEvents"))->findChildren<QLabel*>())
            if (label->text() == QStringLiteral("Turn by")) return label->font().pixelSize();
        return 0;
    };
    const int ownSize = blockFont();
    ASSERT_GT(ownSize, 0);
    auto* scroll = Find<QAbstractScrollArea>(canvas, QStringLiteral("SagaBlocksEventsScroll"));
    ASSERT_NE(scroll, nullptr);
    const auto wheel = [scroll](int turn)
    {
        const QPointF at(200, 120);
        QWheelEvent event(at, scroll->viewport()->mapToGlobal(at), QPoint(), QPoint(0, turn), Qt::NoButton,
            Qt::ControlModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(scroll->viewport(), &event);
    };
    wheel(120);
    wheel(120);
    EXPECT_DOUBLE_EQ(canvas.Zoom(), 1.2) << "each notch is a step, at once";
    QPointer<QWidget> picture = Find<QWidget>(canvas, QStringLiteral("SagaBlocksZoomPicture"));
    ASSERT_FALSE(picture.isNull()) << "a picture of the view grows meanwhile";
    EXPECT_TRUE(picture->isVisible());
    EXPECT_EQ(blockFont(), ownSize) << "the blocks wait until the wheel rests";

    QElapsedTimer rest;
    rest.start();
    while (rest.elapsed() < 400) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    EXPECT_TRUE(picture.isNull() || !picture->isVisible()) << "the picture gives way to the blocks";
    EXPECT_GT(blockFont(), ownSize) << "built at their new size";

    // A touchpad's small turns add up to a step.
    for (int turn = 0; turn < 3; ++turn) wheel(-30);
    EXPECT_DOUBLE_EQ(canvas.Zoom(), 1.2);
    wheel(-30);
    EXPECT_DOUBLE_EQ(canvas.Zoom(), 1.1);
}
