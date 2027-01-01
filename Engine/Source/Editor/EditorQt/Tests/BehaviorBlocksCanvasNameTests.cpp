// SPDX-License-Identifier: MPL-2.0
/// @file BehaviorBlocksCanvasNameTests.cpp
/// @brief Block canvas tests for boxes that name something: the list under
///        a box, its previews, and the mark of a name that is not there.

#include "../Private/SagaEditorQt/Panels/SoundPreview.h"
#include "BehaviorBlocksCanvasTestsSupport.h"
#include "SagaEditorQt/Panels/BehaviorBlocksCanvas.h"

#include <gtest/gtest.h>

#include <QElapsedTimer>
#include <QKeyEvent>
#include <QListWidget>

#include <filesystem>

using namespace BehaviorBlocksCanvasTestsSupport;
using SagaEditor::BlockName;
using SagaEditor::BlockNameKind;

namespace
{
// Goes to a scene, plays a sound and, inside an if, comes near an object.
constexpr const char* kNamesProjection = R"json({
  "documentId": "lab", "documentVersion": 1, "sourceHash": "sha256:x",
  "behaviors": [{"type": "Lab", "missingEvents": [], "variables": [], "events": [{
    "id": "Lab/OnStart", "event": "OnStart", "label": "When the game starts", "kind": "event", "startLine": 3,
    "blocks": [
      {"id": "Lab/OnStart/0", "templateId": "game.load-scene", "category": "Game", "label": "go to scene {name}",
       "code": "World.LoadScene(\"Levle2\");", "container": false, "bodies": [], "startLine": 5, "endLine": 5,
       "words": [{"t": "w", "x": "go to scene"}, {"t": "slot", "x": "Levle2", "slot": 0}], "tokens": [],
       "slots": [{"name": "name", "kind": "Text", "value": "Levle2", "editable": true}]},
      {"id": "Lab/OnStart/1", "templateId": "api:M:SagaEngine.Scripting.SagaScript.PlaySound(System.String)",
       "category": "Game", "label": "play sound {sound}", "code": "PlaySound(\"saga.coin\");", "container": false,
       "bodies": [], "startLine": 6, "endLine": 6,
       "words": [{"t": "w", "x": "play sound"}, {"t": "slot", "x": "saga.coin", "slot": 0}], "tokens": [],
       "slots": [{"name": "sound", "kind": "Text", "value": "saga.coin", "editable": true}]},
      {"id": "Lab/OnStart/2", "templateId": "control.if-near", "category": "Control",
       "label": "if near {target} within {meters} meters", "code": "if (IsNear(\"Player\", 1)) ...",
       "container": true, "startLine": 7, "endLine": 9,
       "words": [{"t": "kw", "x": "if near"}, {"t": "slot", "x": "Player", "slot": 0}, {"t": "w", "x": "within"},
                 {"t": "slot", "x": "1", "slot": 1}], "tokens": [],
       "slots": [{"name": "target", "kind": "Text", "value": "Player", "editable": true},
                 {"name": "meters", "kind": "Number", "value": "1", "editable": true}],
       "bodies": [{"key": "", "label": "", "id": "Lab/OnStart/2", "blocks": []}]}]}]}],
  "palette": []
})json";

BlockName Named(const char* name, const char* label = "")
{
    BlockName entry;
    entry.name = name;
    entry.label = label;
    return entry;
}

struct NamesCanvas
{
    std::map<BlockNameKind, std::vector<BlockName>> names{
        {BlockNameKind::Scene, {Named("Level1"), Named("Level2")}},
        {BlockNameKind::Sound, {Named("saga.coin"), Named("saga.win")}},
        {BlockNameKind::Object, {Named("player", "Player"), Named("front-door", "Front Door")}}};
    std::vector<std::string> pointed;
    std::vector<SagaEditor::BehaviorBlockOperation> applied;
    SagaEditor::BehaviorBlocksCanvas canvas;

    NamesCanvas()
    {
        canvas.SetOperationHandler([this](const SagaEditor::BehaviorBlockOperation& operation)
        { applied.push_back(operation); return std::string{}; });
        SagaEditor::BlockNameSource source;
        source.names = [this](BlockNameKind kind) { return names[kind]; };
        source.pointAt = [this](const std::string& id) { pointed.push_back(id); };
        canvas.SetNameSource(std::move(source));
        canvas.SetTheme(SagaEditor::BlockTheme::SwissLabel);
        canvas.resize(1200, 700);
        canvas.Present(SagaEditor::ParseBehaviorBlocksProjection(kNamesProjection));
        canvas.show();
        QApplication::processEvents();
    }

    /// The ▾ or the mark beside a box; the box is a block's text.
    QToolButton* Beside(const char* slot, const char* button)
    {
        auto* line = Find<QLineEdit>(canvas, QString::fromLatin1(slot));
        return line ? line->parentWidget()->findChild<QToolButton*>(QString::fromLatin1(button)) : nullptr;
    }

    QWidget* Open(const char* slot)
    {
        auto* pick = Beside(slot, "saga.blocks.namePicker");
        if (!pick) return nullptr;
        pick->click();
        QApplication::processEvents();
        return Picker();
    }

    QWidget* Picker()
    {
        for (auto* picker : canvas.findChildren<QFrame*>(QStringLiteral("SagaBlocksNamePicker")))
            if (picker->isVisible()) return picker;
        return nullptr;
    }
};

void Press(QWidget& widget, int key)
{
    QKeyEvent press(QEvent::KeyPress, key, Qt::NoModifier);
    QApplication::sendEvent(&widget, &press);
}
} // namespace

TEST(BehaviorBlocksCanvasTests, AWrongNameIsMarkedAndOneClickWritesTheRightOne)
{
    (void)Application();
    NamesCanvas lab;
    EXPECT_EQ(lab.Beside("saga.blocks.slot.Lab/OnStart/1.0", "saga.blocks.nameProblem"), nullptr)
        << "the sound is there";
    EXPECT_EQ(lab.Beside("saga.blocks.slot.Lab/OnStart/2.1", "saga.blocks.namePicker"), nullptr)
        << "a number names nothing";
    auto* mark = lab.Beside("saga.blocks.slot.Lab/OnStart/0.0", "saga.blocks.nameProblem");
    ASSERT_NE(mark, nullptr);
    EXPECT_EQ(mark->text(), QStringLiteral("Level2?"));
    EXPECT_TRUE(mark->toolTip().contains(QStringLiteral("Levle2")));
    mark->click();
    QApplication::processEvents();
    ASSERT_EQ(lab.applied.size(), 1u);
    EXPECT_EQ(lab.applied[0].kind, "setSlot");
    EXPECT_EQ(lab.applied[0].blockId, "Lab/OnStart/0");
    EXPECT_EQ(lab.applied[0].value, "Level2");

    auto* object = lab.Beside("saga.blocks.slot.Lab/OnStart/2.0", "saga.blocks.nameProblem");
    ASSERT_NE(object, nullptr) << "a game looks for \"player\", not for \"Player\"";
    EXPECT_EQ(object->text(), QStringLiteral("player?"));
}

TEST(BehaviorBlocksCanvasTests, AnObjectIsPickedFromItsListAndMarkedInTheScene)
{
    (void)Application();
    NamesCanvas lab;
    auto* picker = lab.Open("saga.blocks.slot.Lab/OnStart/2.0");
    ASSERT_NE(picker, nullptr);
    auto* search = Find<QLineEdit>(*picker, QStringLiteral("SagaBlocksNameSearch"));
    auto* list = Find<QListWidget>(*picker, QStringLiteral("SagaBlocksNameList"));
    ASSERT_TRUE(search && list);
    ASSERT_EQ(list->count(), 2);
    EXPECT_TRUE(list->item(1)->text().startsWith(QStringLiteral("Front Door")));
    search->setText(QStringLiteral("door"));
    EXPECT_TRUE(list->item(0)->isHidden());
    ASSERT_FALSE(lab.pointed.empty());
    EXPECT_EQ(lab.pointed.back(), "front-door") << "the scene shows which object it is";
    Press(*search, Qt::Key_Return);
    for (int round = 0; round < 3; ++round) QApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    ASSERT_EQ(lab.applied.size(), 1u);
    EXPECT_EQ(lab.applied[0].value, "front-door") << "the C# says what the game looks for";
    EXPECT_EQ(lab.pointed.back(), "") << "and the mark goes with the list";
    EXPECT_EQ(lab.Picker(), nullptr);
}

TEST(BehaviorBlocksCanvasTests, LeavingTheListChangesNothing)
{
    (void)Application();
    NamesCanvas lab;
    auto* picker = lab.Open("saga.blocks.slot.Lab/OnStart/0.0");
    ASSERT_NE(picker, nullptr);
    Press(*picker, Qt::Key_Escape);
    QApplication::processEvents();
    EXPECT_EQ(lab.Picker(), nullptr);
    EXPECT_TRUE(lab.applied.empty());
}

TEST(BehaviorBlocksCanvasTests, EverySoundHasAButtonToListenToIt)
{
    (void)Application();
    NamesCanvas lab;
    auto* picker = lab.Open("saga.blocks.slot.Lab/OnStart/1.0");
    ASSERT_NE(picker, nullptr);
    const auto buttons = picker->findChildren<QToolButton*>(QStringLiteral("SagaBlocksNameListen"));
    ASSERT_EQ(buttons.size(), 2);
    EXPECT_EQ(buttons[0]->property("sagaName").toString(), QStringLiteral("saga.coin"));
    buttons[0]->click();
    auto* note = Find<QLabel>(*picker, QStringLiteral("SagaBlocksNameNote"));
    ASSERT_NE(note, nullptr);
    EXPECT_TRUE(note->isVisible()) << "a sound without a file says so";
    EXPECT_TRUE(lab.applied.empty()) << "listening does not pick";
}

TEST(BehaviorBlocksCanvasTests, ARenamedSceneIsLookedForAgain)
{
    (void)Application();
    NamesCanvas lab;
    lab.names[BlockNameKind::Scene].push_back(Named("Levle2"));
    lab.canvas.RefreshNames();
    for (int round = 0; round < 3; ++round) QApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    EXPECT_EQ(lab.Beside("saga.blocks.slot.Lab/OnStart/0.0", "saga.blocks.nameProblem"), nullptr);
    EXPECT_NE(lab.Beside("saga.blocks.slot.Lab/OnStart/0.0", "saga.blocks.namePicker"), nullptr);
}

TEST(SoundPreviewTests, ASoundThatCannotBeReadSaysWhy)
{
    (void)Application();
    SagaEditor::SoundPreview preview;
    QString problem;
    preview.SetChanged([&problem](const QString& why) { if (!why.isEmpty()) problem = why; });
    preview.Play(std::filesystem::temp_directory_path() / "saga-no-such-bank.json", "saga.coin");
    QElapsedTimer clock;
    clock.start();
    while (problem.isEmpty() && clock.elapsed() < 5000) QApplication::processEvents(QEventLoop::AllEvents, 20);
    EXPECT_FALSE(problem.isEmpty()) << "without a sound device or without the file";
    EXPECT_EQ(preview.Playing(), "");
}
