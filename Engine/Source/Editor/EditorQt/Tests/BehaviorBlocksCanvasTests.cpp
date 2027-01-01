// SPDX-License-Identifier: MPL-2.0

#include "SagaEditorQt/Panels/BehaviorBlocksCanvas.h"
#include "BehaviorBlocksCanvasTestsSupport.h"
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
using namespace BehaviorBlocksCanvasTestsSupport;

namespace
{

constexpr const char* kSource =
    "public sealed class Door : SagaBehavior\n{\n    private float speed = 2;\n\n"
    "    public override void OnUpdate(float deltaTime)\n    {\n"
    "        Self.Rotate(0, 90 * deltaTime, 0);\n        Console.Beep();\n"
    "        if (speed > 1)\n        {\n            Self.Visible = true;\n        }\n"
    "        else\n        {\n        }\n    }\n}\n";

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

} // namespace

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
