// SPDX-License-Identifier: MPL-2.0
/// @file BehaviorBlocksCanvasStackTests.cpp
/// @brief Block canvas tests for containers, zoom, loose stacks, scripts,
///        variables, watching and dropping blocks.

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
    // A sanitizer build takes much longer to build the blocks.
    const auto givenWay = [&picture] { return picture.isNull() || !picture->isVisible(); };
    while (!givenWay() && rest.elapsed() < 10000) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    EXPECT_TRUE(givenWay()) << "the picture gives way to the blocks";
    EXPECT_GT(blockFont(), ownSize) << "built at their new size";

    // A touchpad's small turns add up to a step.
    for (int turn = 0; turn < 3; ++turn) wheel(-30);
    EXPECT_DOUBLE_EQ(canvas.Zoom(), 1.2);
    wheel(-30);
    EXPECT_DOUBLE_EQ(canvas.Zoom(), 1.1);
}
