// SPDX-License-Identifier: MPL-2.0
/// @file SagaWorkModesUiTests.cpp
/// @brief Rendered product workflow for switching between the official modes.

#include "SagaLauncherUiTestSupport.h"

#include <gtest/gtest.h>

#include <QApplication>
#include <QComboBox>
#include <QDockWidget>
#include <QLineEdit>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTabBar>
#include <QTemporaryDir>
#include <QTextCursor>
#include <QToolButton>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace
{
std::string ReadWorkModeFile(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), {}};
}

TEST(SagaWorkModesUiTest,
     XcbModeSwitchesPreserveArenaRushAndUnsavedCode)
{
    if (QApplication::platformName() != QStringLiteral("xcb"))
        GTEST_SKIP() << "This rendered product integration requires Qt xcb.";
    const auto evidenceValue = qgetenv("SAGA_XCB_EVIDENCE_DIR");
    ASSERT_FALSE(evidenceValue.isEmpty());
    const auto evidence = std::filesystem::path(evidenceValue.toStdString());
    std::filesystem::create_directories(evidence);

    QTemporaryDir materialization;
    ASSERT_TRUE(materialization.isValid());
    const auto projectRoot = std::filesystem::path(
        materialization.path().toStdString()) / "ArenaRush";
    ASSERT_TRUE(MaterializeArenaRushProject(projectRoot));
    const auto projectPath = projectRoot / "ArenaRush.sagaproj";
    const auto lockPath = projectRoot / "SagaPackage.lock";
    const auto sourcePath = projectRoot / "Scripts/ArenaRushGameMode.cs";
    const std::string projectBefore = ReadWorkModeFile(projectPath);
    const std::string lockBefore = ReadWorkModeFile(lockPath);
    const std::string sourceBefore = ReadWorkModeFile(sourcePath);

    SagaProduct::SagaMainWindow window(
        QApplication::applicationFilePath().toStdString(), {},
        "quick-production");
    ASSERT_TRUE(window.OpenProject(projectPath));
    window.show();
    QApplication::processEvents();

    const auto switchTo = [&window](const char* modeId)
    {
        auto* button = window.findChild<QToolButton*>(
            QStringLiteral("SagaWorkModeSwitcher.%1").arg(QString::fromLatin1(modeId)));
        if (button)
            button->click();
        QApplication::processEvents();
        button = window.findChild<QToolButton*>(
            QStringLiteral("SagaWorkModeSwitcher.%1").arg(QString::fromLatin1(modeId)));
        return button != nullptr && button->isChecked();
    };
    auto* quick = window.findChild<QToolButton*>(
        QStringLiteral("SagaWorkModeSwitcher.quick-production"));
    ASSERT_NE(quick, nullptr);
    EXPECT_TRUE(quick->isChecked());

    auto* codeDock = window.findChild<QDockWidget*>("saga.panel.code_box");
    ASSERT_NE(codeDock, nullptr);
    codeDock->show();
    auto* scripts = codeDock->findChild<QTabBar*>("CodeBoxScriptTabs");
    ASSERT_NE(scripts, nullptr);
    int sourceIndex = 0;
    while (sourceIndex < scripts->count() &&
           scripts->tabText(sourceIndex) != QStringLiteral("ArenaRushGameMode.cs"))
        ++sourceIndex;
    ASSERT_LT(sourceIndex, scripts->count());
    scripts->setCurrentIndex(sourceIndex);
    const auto selectedPath = scripts->tabToolTip(sourceIndex);
    ASSERT_FALSE(selectedPath.isEmpty());
    auto* editor = codeDock->findChild<QPlainTextEdit*>("CodeBoxCSharpEditor");
    ASSERT_NE(editor, nullptr);
    const QString unsavedMarker = QStringLiteral("\n// unsaved-work-mode-proof");
    editor->moveCursor(QTextCursor::End);
    editor->insertPlainText(unsavedMarker);
    const int cursorBefore = editor->textCursor().position();
    const auto unsavedSource = editor->toPlainText();
    ASSERT_TRUE(unsavedSource.endsWith(unsavedMarker));
    const auto checkSource = [&]
    {
        auto* tabs = window.findChild<QTabBar*>("CodeBoxScriptTabs");
        ASSERT_NE(tabs, nullptr);
        ASSERT_GE(tabs->currentIndex(), 0);
        EXPECT_EQ(tabs->tabToolTip(tabs->currentIndex()), selectedPath);
        auto* current = window.findChild<QPlainTextEdit*>("CodeBoxCSharpEditor");
        ASSERT_NE(current, nullptr);
        EXPECT_EQ(current->toPlainText(), unsavedSource);
        EXPECT_EQ(current->textCursor().position(), cursorBefore);
    };

    EXPECT_TRUE(switchTo("balanced"));
    checkSource();
    EXPECT_TRUE(switchTo("full-control"));
    checkSource();

    auto* performanceDock =
        window.findChild<QDockWidget*>("saga.panel.performance_transition");
    ASSERT_NE(performanceDock, nullptr);
    performanceDock->show();
    performanceDock->raise();
    auto* validateProfiles = performanceDock->findChild<QPushButton*>(
        "ValidateBuildProfilesButton");
    auto* createRunInput = performanceDock->findChild<QPushButton*>(
        "CreateBenchmarkRunInputButton");
    auto* reviewConversion = performanceDock->findChild<QPushButton*>(
        "ReviewCollectibleConversionButton");
    auto* compareConversion = performanceDock->findChild<QPushButton*>(
        "CompareCollectibleConversionButton");
    auto* reverseConversion = performanceDock->findChild<QPushButton*>(
        "ReverseCollectibleConversionButton");
    auto* buildStandalone = performanceDock->findChild<QPushButton*>(
        "BuildStandaloneButton");
    auto* cancelStandalone = performanceDock->findChild<QPushButton*>(
        "CancelStandaloneBuildButton");
    auto* standaloneOutput = performanceDock->findChild<QLineEdit*>(
        "StandaloneOutputDirectory");
    auto* benchmarkProfile = performanceDock->findChild<QComboBox*>(
        "BenchmarkProfileSelection");
    auto* performanceStatus = performanceDock->findChild<QLabel*>(
        "PerformanceTransitionStatus");
    auto* performanceOutput = performanceDock->findChild<QPlainTextEdit*>(
        "PerformanceRawResults");
    ASSERT_NE(validateProfiles, nullptr);
    ASSERT_NE(createRunInput, nullptr);
    ASSERT_NE(reviewConversion, nullptr);
    ASSERT_NE(compareConversion, nullptr);
    ASSERT_NE(reverseConversion, nullptr);
    ASSERT_NE(buildStandalone, nullptr);
    ASSERT_NE(cancelStandalone, nullptr);
    ASSERT_NE(standaloneOutput, nullptr);
    ASSERT_NE(benchmarkProfile, nullptr);
    ASSERT_NE(performanceStatus, nullptr);
    ASSERT_NE(performanceOutput, nullptr);
    validateProfiles->click();
    QApplication::processEvents();
    EXPECT_EQ(benchmarkProfile->currentText(),
        QStringLiteral("arena-rush-collectibles"));
    createRunInput->click();
    QApplication::processEvents();
    EXPECT_TRUE(performanceOutput->toPlainText().contains(
        QStringLiteral("arena-rush.collectibles")));
    reviewConversion->click();
    QApplication::processEvents();
    EXPECT_TRUE(performanceOutput->toPlainText().contains(
        QStringLiteral("HighLevel")));
    compareConversion->click();
    QApplication::processEvents();
    EXPECT_TRUE(performanceOutput->toPlainText().contains(
        QStringLiteral("CollectiblesLowLevelBatch")));
    reverseConversion->click();
    QApplication::processEvents();
    EXPECT_EQ(performanceStatus->text(),
        QStringLiteral("No applied conversion is available to reverse."));
    buildStandalone->click();
    QApplication::processEvents();
    EXPECT_EQ(performanceStatus->text(),
        QStringLiteral("Play.Prepare.UnsavedDocuments"));
    ASSERT_TRUE(performanceDock->grab().save(QString::fromStdString(
        (evidence / "performance-transition-full-control.png").string())));

    EXPECT_TRUE(performanceDock->isFloating())
        << "Performance opens in its own window, not under the scene";
    EXPECT_TRUE(switchTo("quick-production"));
    checkSource();
    EXPECT_TRUE(switchTo("full-control"));

    EXPECT_EQ(ReadWorkModeFile(projectPath), projectBefore);
    EXPECT_EQ(ReadWorkModeFile(lockPath), lockBefore);
    EXPECT_EQ(ReadWorkModeFile(sourcePath), sourceBefore);
    checkSource();
    ASSERT_TRUE(window.grab().save(QString::fromStdString(
        (evidence / "work-modes-full-control.png").string())));
}
} // namespace
