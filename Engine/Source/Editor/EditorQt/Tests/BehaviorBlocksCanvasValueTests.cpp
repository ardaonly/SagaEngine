// SPDX-License-Identifier: MPL-2.0
/// @file BehaviorBlocksCanvasValueTests.cpp
/// @brief Block canvas tests for values: measures, dials, the value panel,
///        word choices and value blocks.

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
