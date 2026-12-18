// SPDX-License-Identifier: MPL-2.0
#include "SagaEditor/Panels/ReplayTimelinePanel.h"
#include "SagaEngine/ECS/StandardComponents.h"
#include "SagaEngine/Replay/MultiplayerRecording.h"

#include <QApplication>
#include <QComboBox>
#include <QEventLoop>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPushButton>
#include <QTableView>
#include <QTemporaryDir>
#include <QTimer>
#include <gtest/gtest.h>
#include <fstream>

namespace
{
using namespace SagaEngine::Replay;
using SagaEditor::ReplayTimelinePanel;

void EnsureApplication()
{
    if (QApplication::instance()) return;
    qputenv("QT_QPA_PLATFORM", "offscreen");
    static int argc = 1;
    static char name[] = "SagaReplayTests";
    static char* argv[] = {name, nullptr};
    static QApplication app(argc, argv);
}

class ReplayTimelineTests : public testing::Test
{
protected:
    void SetUp() override
    {
        EnsureApplication();
        SagaEngine::ECS::EnsureStandardComponentsRegistered();
        ASSERT_TRUE(folder.isValid());
#ifdef _WIN32
        root = folder.path().toStdWString();
#else
        root = folder.path().toStdString();
#endif
        panel = std::make_unique<ReplayTimelinePanel>();
        widget = panel->Widget();
        widget->resize(980, 290);
        widget->show();
        QApplication::processEvents();
        tick = widget->findChild<QLineEdit*>("ReplayTick");
        table = widget->findChild<QTableView*>("ReplayRows");
        ASSERT_NE(tick, nullptr);
        ASSERT_NE(table, nullptr);
    }

    void MakeNet()
    {
        MultiplayerRecording net{"match", 30};
        NetCheckpoint frame;
        frame.localPlayer = 7;
        frame.players = {7};
        ASSERT_EQ(net.Capture(100, world, frame), WorldRecordResult::Ok);
        const NetEvent events[]{{105, NetEventKind::Received, 0, 0, 4, 42, true},
                                {105, NetEventKind::Sent, 7, 0, 2, 12, false}};
        ASSERT_EQ(net.Capture(110, world, frame, events), WorldRecordResult::Ok);
        ASSERT_EQ(net.Save(root / "client.saganet"), WorldRecordResult::Ok);
        ASSERT_TRUE(panel->OpenRecording(root / "client.saganet"));
    }

    QPushButton* Button(const char* name) { return widget->findChild<QPushButton*>(name); }

    QTemporaryDir folder;
    std::filesystem::path root;
    SagaEngine::ECS::WorldState world;
    std::unique_ptr<ReplayTimelinePanel> panel;
    QWidget* widget = nullptr;
    QLineEdit* tick = nullptr;
    QTableView* table = nullptr;
};

TEST_F(ReplayTimelineTests, OpensEmptyAndDisablesPlaybackForOneSnapshot)
{
    EXPECT_EQ(panel->GetPanelId(), "saga.panel.replay_timeline");
    EXPECT_EQ(panel->GetTitle(), "Replay Timeline");
    EXPECT_FALSE(Button("ReplayPlay")->isEnabled());
    WorldRecording tape;
    ASSERT_EQ(tape.Capture(42, world), WorldRecordResult::Ok);
    const auto path = root / "single.sagaworld";
    ASSERT_EQ(tape.Save(path), WorldRecordResult::Ok);
    ASSERT_TRUE(panel->OpenRecording(path));
    EXPECT_EQ(tick->text().toUInt(), 42u);
    EXPECT_FALSE(Button("ReplayPlay")->isEnabled());
    EXPECT_FALSE(Button("ReplayForward")->isEnabled());
    EXPECT_EQ(table->model()->rowCount(), 1);
    EXPECT_FALSE(widget->findChild<QComboBox*>("ReplayLane")->isEnabled());
}

TEST_F(ReplayTimelineTests, EventClickShowsAbsoluteTickAndPreviousSnapshot)
{
    MakeNet();
    auto* model = table->model();
    ASSERT_EQ(model->rowCount(), 2);
    EXPECT_EQ(model->index(0, 2).data().toString(), QStringLiteral("Received"));
    EXPECT_EQ(model->index(1, 2).data().toString(), QStringLiteral("Sent"));
    EXPECT_TRUE(model->index(0, 3).data().toString().contains("42 B"));
    EXPECT_TRUE(widget->findChild<QLabel*>("ReplayStatus")->text().contains("Client 7"));
    Button("ReplayPlay")->click();
    table->clicked(model->index(1, 0));
    EXPECT_EQ(Button("ReplayPlay")->text(), QStringLiteral("Play"));
    EXPECT_EQ(tick->text().toUInt(), 105u);
    EXPECT_TRUE(widget->findChild<QLabel*>("ReplaySummary")->text().contains("Snapshot 100"));
    Button("ReplayPrevious")->click();
    EXPECT_EQ(tick->text().toUInt(), 100u);
    Button("ReplayNext")->click();
    EXPECT_EQ(tick->text().toUInt(), 110u);
    EXPECT_FALSE(Button("ReplayNext")->isEnabled());
    Button("ReplayBack")->click();
    EXPECT_EQ(tick->text().toUInt(), 109u);
    widget->findChild<QComboBox*>("ReplayLane")->setCurrentIndex(0);
    table->activated(model->index(0, 0));
    EXPECT_EQ(tick->text().toUInt(), 100u);
}

TEST_F(ReplayTimelineTests, ScrubAndExactInputSupportFullUnsignedTickRange)
{
    WorldRecording tape;
    ASSERT_EQ(tape.Capture(0, world), WorldRecordResult::Ok);
    ASSERT_EQ(tape.Capture(UINT32_MAX, world), WorldRecordResult::Ok);
    const auto path = root / "large.sagaworld";
    ASSERT_EQ(tape.Save(path), WorldRecordResult::Ok);
    ASSERT_TRUE(panel->OpenRecording(path));
    auto* ruler = widget->findChild<QWidget*>("ReplayRuler");
    ASSERT_NE(ruler, nullptr);
    const QPointF edge(ruler->width() - 1, 10);
    QMouseEvent mouse(QEvent::MouseButtonPress, edge, edge, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(ruler, &mouse);
    EXPECT_EQ(tick->text().toUInt(), UINT32_MAX);
    QKeyEvent left(QEvent::KeyPress, Qt::Key_Left, Qt::NoModifier);
    QApplication::sendEvent(ruler, &left);
    EXPECT_EQ(tick->text().toUInt(), UINT32_MAX - 1);
    tick->setText("3000000000");
    tick->setModified(true);
    tick->editingFinished();
    EXPECT_EQ(tick->text().toUInt(), 3000000000u);
    Button("ReplayForward")->click();
    EXPECT_EQ(tick->text().toUInt(), 3000000001u);
    tick->setText("9999999999");
    tick->setModified(true);
    tick->editingFinished();
    EXPECT_EQ(tick->text().toUInt(), 3000000001u);
}

TEST_F(ReplayTimelineTests, BadFilePreservesRowsAndWorldReplacementClearsNetwork)
{
    MakeNet();
    Button("ReplayForward")->click();
    std::ofstream(root / "bad.saganet", std::ios::binary) << "broken";
    EXPECT_FALSE(panel->OpenRecording(root / "bad.saganet"));
    EXPECT_EQ(tick->text().toUInt(), 101u);
    EXPECT_EQ(table->model()->rowCount(), 2);
    EXPECT_TRUE(widget->findChild<QLabel*>("ReplayStatus")->text().contains("client.saganet"));
    WorldRecording tape;
    ASSERT_EQ(tape.Capture(91, world), WorldRecordResult::Ok);
    ASSERT_EQ(tape.Save(root / "world.sagaworld"), WorldRecordResult::Ok);
    ASSERT_TRUE(panel->OpenRecording(root / "world.sagaworld"));
    EXPECT_EQ(table->model()->rowCount(), 1);
    EXPECT_EQ(table->model()->index(0, 0).data().toUInt(), 91u);
    EXPECT_FALSE(widget->findChild<QComboBox*>("ReplayLane")->isEnabled());
}

TEST_F(ReplayTimelineTests, ElapsedTimeAdvancesAndHiddenDockPauses)
{
    MakeNet();
    auto* play = Button("ReplayPlay");
    widget->findChild<QComboBox*>("ReplaySpeed")->setCurrentIndex(4);
    play->click();
    QEventLoop loop;
    QTimer::singleShot(180, &loop, &QEventLoop::quit);
    loop.exec();
    EXPECT_EQ(tick->text().toUInt(), 110u);
    EXPECT_EQ(play->text(), QStringLiteral("Play"));
    play->click();
    EXPECT_EQ(tick->text().toUInt(), 100u);
    widget->hide();
    EXPECT_EQ(play->text(), QStringLiteral("Play"));
}

TEST_F(ReplayTimelineTests, ComparisonSeeksFirstDifferenceAndKeepsPrimaryClock)
{
    EXPECT_FALSE(Button("ReplayCompare")->isEnabled());
    MakeNet();
    EXPECT_TRUE(Button("ReplayCompare")->isEnabled());
    MultiplayerRecording other{"match", 30};
    NetCheckpoint frame;
    frame.players = {7};
    ASSERT_EQ(other.Capture(50, world, frame), WorldRecordResult::Ok);
    frame.state = {{15, "Race", "score", 8}};
    ASSERT_EQ(other.Capture(60, world, frame), WorldRecordResult::Ok);
    const auto path = root / "server.saganet";
    ASSERT_EQ(other.Save(path), WorldRecordResult::Ok);
    ASSERT_TRUE(panel->CompareRecording(path, 100, 50));
    EXPECT_EQ(tick->text().toUInt(), 110u);
    auto* model = table->model();
    ASSERT_EQ(model->rowCount(), 1);
    ASSERT_EQ(model->columnCount(), 5);
    EXPECT_EQ(model->index(0, 0).data().toUInt(), 110u);
    EXPECT_EQ(model->index(0, 1).data().toUInt(), 60u);
    EXPECT_TRUE(model->index(0, 2).data().toString().contains("#15   Race.score"));
    EXPECT_EQ(model->index(0, 3).data().toString(), QStringLiteral("<missing>"));
    EXPECT_EQ(model->index(0, 4).data().toString(), QStringLiteral("int 8"));
    EXPECT_TRUE(model->headerData(3, Qt::Horizontal).toString().contains("Client"));
    EXPECT_TRUE(model->headerData(4, Qt::Horizontal).toString().contains("Server"));
    auto* lane = widget->findChild<QComboBox*>("ReplayLane");
    lane->setCurrentIndex(1);
    table->clicked(model->index(0, 0));
    EXPECT_EQ(tick->text().toUInt(), 105u);
    lane->setCurrentIndex(2);
    table->clicked(model->index(0, 0));
    EXPECT_EQ(tick->text().toUInt(), 110u);
    EXPECT_TRUE(widget->findChild<QLabel*>("ReplayComparison")->text().contains("2 paired"));
    ASSERT_TRUE(panel->OpenRecording(path));
    EXPECT_EQ(lane->count(), 2);
    EXPECT_FALSE(widget->findChild<QLabel*>("ReplayComparison")->isVisible());
    EXPECT_EQ(model->columnCount(), 4);
}

TEST_F(ReplayTimelineTests, NoDifferencesAndNoComparablePairsHaveDistinctResults)
{
    MakeNet();
    MultiplayerRecording other{"match", 30};
    NetCheckpoint frame;
    frame.players = {7};
    ASSERT_EQ(other.Capture(0, world, frame), WorldRecordResult::Ok);
    ASSERT_EQ(other.Capture(10, world, frame), WorldRecordResult::Ok);
    const auto path = root / "server.saganet";
    ASSERT_EQ(other.Save(path), WorldRecordResult::Ok);
    Button("ReplayForward")->click();
    ASSERT_TRUE(panel->CompareRecording(path, 100, 0));
    EXPECT_EQ(tick->text().toUInt(), 101u);
    EXPECT_TRUE(widget->findChild<QLabel*>("ReplayComparison")->text().contains("0 differences"));
    EXPECT_EQ(table->model()->rowCount(), 0);
    EXPECT_FALSE(panel->CompareRecording(path, 101, 0));
    EXPECT_TRUE(widget->findChild<QLabel*>("ReplayStatus")->text().contains("No exact snapshot pairs"));
    EXPECT_FALSE(widget->findChild<QLabel*>("ReplayComparison")->isVisible());
    EXPECT_EQ(table->model()->rowCount(), 2);
    EXPECT_EQ(tick->text().toUInt(), 101u);
    EXPECT_FALSE(panel->CompareRecording(root / "client.saganet", 100, 100));
    EXPECT_TRUE(widget->findChild<QLabel*>("ReplayStatus")->text().contains("one server"));
    EXPECT_FALSE(panel->CompareRecording(root / "unavailable.saganet", 100, 100));
    EXPECT_EQ(tick->text().toUInt(), 101u);
}

TEST_F(ReplayTimelineTests, ExportsThenChecksAgainstTheServerAndSeeksTheClientMismatch)
{
    MakeNet();
    const auto test = root / "score.sagatest";
    EXPECT_FALSE(panel->SaveTest(test));
    MultiplayerRecording other{"match", 30};
    NetCheckpoint frame;
    frame.players = {7};
    ASSERT_EQ(other.Capture(0, world, frame), WorldRecordResult::Ok);
    frame.state = {{91, "Race", "score", 3}};
    ASSERT_EQ(other.Capture(10, world, frame), WorldRecordResult::Ok);
    const auto path = root / "server.saganet";
    ASSERT_EQ(other.Save(path), WorldRecordResult::Ok);
    ASSERT_TRUE(panel->CompareRecording(path, 100, 0));
    ASSERT_TRUE(panel->SaveTest(test));
    EXPECT_FALSE(panel->SaveTest(test));
    ASSERT_TRUE(panel->OpenRecording(root / "client.saganet"));
    EXPECT_FALSE(panel->SaveTest(root / "stale.sagatest"));
    EXPECT_FALSE(panel->CheckTest(test));
    EXPECT_EQ(tick->text().toUInt(), 110u);
    auto* message = widget->findChild<QLabel*>("ReplayTestResult");
    ASSERT_NE(message, nullptr);
    EXPECT_TRUE(message->text().contains("Race.score"));
    EXPECT_TRUE(message->text().contains("int 3"));
    EXPECT_TRUE(message->text().contains("<missing>"));
    ASSERT_TRUE(panel->OpenRecording(path));
    EXPECT_FALSE(Button("ReplayTests")->isEnabled());
    EXPECT_FALSE(panel->CheckTest(test));
}

TEST_F(ReplayTimelineTests, SingleSnapshotExportRejectsGapsAndPassesMatchingClient)
{
    MakeNet();
    MultiplayerRecording other{"match", 30};
    NetCheckpoint frame;
    frame.players = {7};
    ASSERT_EQ(other.Capture(0, world, frame), WorldRecordResult::Ok);
    ASSERT_EQ(other.Capture(10, world, frame), WorldRecordResult::Ok);
    ASSERT_EQ(other.Save(root / "server.saganet"), WorldRecordResult::Ok);
    ASSERT_TRUE(panel->CompareRecording(root / "server.saganet", 100, 0));
    const auto test = root / "tick.sagatest";
    Button("ReplayForward")->click();
    EXPECT_FALSE(panel->SaveTest(test, true));
    EXPECT_FALSE(std::filesystem::exists(test));
    Button("ReplayNext")->click();
    ASSERT_TRUE(panel->SaveTest(test, true));
    EXPECT_TRUE(panel->CheckTest(test));
    EXPECT_TRUE(widget->findChild<QLabel*>("ReplayTestResult")->text().contains("PASS"));
}

TEST_F(ReplayTimelineTests, DockCanBeDestroyedBeforeThePanel)
{
    MakeNet();
    Button("ReplayPlay")->click();
    delete widget;
    EXPECT_EQ(panel->Widget(), nullptr);
    panel->OnShutdown();
    EXPECT_FALSE(panel->OpenRecording(root / "client.saganet"));
}
} // namespace
