// SPDX-License-Identifier: MPL-2.0
/// @file PanelStageTests.cpp
/// @brief A docked panel fills the editor window or the screen, goes back
///        with Esc, and grows from its strip.

#include "SagaEditorQt/Panels/PanelStage.h"

#include <gtest/gtest.h>

#include <QApplication>
#include <QDockWidget>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QStatusBar>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>

#include <memory>

namespace
{
QApplication& Application()
{
    static int argc = 1;
    static char name[] = "PanelStageTests";
    static char* argv[] = {name, nullptr};
    static auto* app = []
    {
        if (auto* existing = qobject_cast<QApplication*>(QCoreApplication::instance())) return existing;
        qputenv("QT_QPA_PLATFORM", "offscreen");
        return new QApplication(argc, argv);
    }();
    return *app;
}

void Settle()
{
    for (int round = 0; round < 3; ++round)
    {
        QApplication::processEvents();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }
}

/// Esc as the keyboard delivers it: the override first, then the press.
void PressEscape(QWidget* focus)
{
    QKeyEvent override(QEvent::ShortcutOverride, Qt::Key_Escape, Qt::NoModifier);
    override.ignore();
    QApplication::sendEvent(focus, &override);
    QKeyEvent press(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(focus, &press);
    QKeyEvent release(QEvent::KeyRelease, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(focus, &release);
    Settle();
}

struct Editor
{
    // The application exists before the first widget.
    bool started = (Application(), true);
    QMainWindow window;
    QToolBar* header = nullptr;
    QWidget* scene = nullptr;
    QDockWidget* dock = nullptr;
    QWidget* holder = nullptr;
    QVBoxLayout* holderLayout = nullptr;
    SagaEditor::PanelResizeGrip* grip = nullptr;
    QWidget* content = nullptr;
    QPlainTextEdit* code = nullptr;
    QLineEdit* filter = nullptr;
    SagaEditor::PanelStage* stage = nullptr;

    Editor()
    {
        window.resize(1200, 800);
        header = window.addToolBar(QStringLiteral("Header"));
        header->addAction(QStringLiteral("Play"));
        scene = new QLabel(QStringLiteral("Scene"));
        window.setCentralWidget(scene);
        window.statusBar()->showMessage(QStringLiteral("Ready"));
        dock = new QDockWidget(QStringLiteral("Code Box"), &window);
        dock->setObjectName(QStringLiteral("saga.panel.code_box"));
        holder = new QWidget();
        holderLayout = new QVBoxLayout(holder);
        holderLayout->setContentsMargins(0, 0, 0, 0);
        grip = new SagaEditor::PanelResizeGrip(holder);
        holderLayout->addWidget(grip);
        content = new QWidget(holder);
        auto* contentLayout = new QVBoxLayout(content);
        filter = new QLineEdit(content);
        code = new QPlainTextEdit(content);
        contentLayout->addWidget(filter);
        contentLayout->addWidget(code, 1);
        holderLayout->addWidget(content, 1);
        dock->setWidget(holder);
        window.addDockWidget(Qt::BottomDockWidgetArea, dock);
        stage = new SagaEditor::PanelStage(holder, holderLayout, content, QStringLiteral("Code Box"));
        window.show();
        window.activateWindow();
        Settle();
    }
};
} // namespace

TEST(PanelStageTests, ThePanelFillsTheEditorWindowAndEscBringsItBack)
{
    Editor editor;
    editor.code->setPlainText(QStringLiteral("public sealed class Door {}"));
    editor.code->setFocus();
    Settle();
    int changes = 0;
    editor.stage->onChanged = [&changes](SagaEditor::PanelStage::Mode) { ++changes; };

    editor.stage->Show(SagaEditor::PanelStage::Mode::Expanded);
    Settle();
    ASSERT_EQ(editor.stage->CurrentMode(), SagaEditor::PanelStage::Mode::Expanded);
    QWidget* overlay = editor.stage->Stage();
    ASSERT_NE(overlay, nullptr);
    EXPECT_EQ(overlay->parentWidget(), &editor.window) << "it covers the editor, not a window of its own";
    EXPECT_TRUE(overlay->isAncestorOf(editor.code));
    EXPECT_TRUE(editor.code->isVisible());
    // Under the header, above the status line, across the scene and the zones.
    EXPECT_EQ(overlay->geometry().top(), editor.header->geometry().bottom() + 1);
    EXPECT_EQ(overlay->geometry().bottom(), editor.window.statusBar()->geometry().top() - 1);
    EXPECT_EQ(overlay->width(), editor.window.width());
    EXPECT_GT(overlay->height(), editor.dock->height());
    auto* note = editor.holder->findChild<QLabel*>(QStringLiteral("PanelStagePlaceholderText"));
    ASSERT_NE(note, nullptr);
    EXPECT_TRUE(note->isVisibleTo(editor.holder)) << "the dock says where the panel went";
    EXPECT_EQ(editor.code->toPlainText(), QStringLiteral("public sealed class Door {}"));
    EXPECT_EQ(QApplication::focusWidget(), editor.code) << "the cursor stays where it was";

    editor.window.resize(1400, 900);
    Settle();
    EXPECT_EQ(overlay->width(), 1400) << "it follows the editor window";

    PressEscape(editor.code);
    EXPECT_EQ(editor.stage->CurrentMode(), SagaEditor::PanelStage::Mode::Docked);
    EXPECT_TRUE(editor.holder->isAncestorOf(editor.code)) << "back in its zone";
    EXPECT_FALSE(note->isVisibleTo(editor.holder));
    EXPECT_EQ(editor.stage->Stage(), nullptr);
    EXPECT_EQ(changes, 2);
}

TEST(PanelStageTests, FullScreenOpensItsOwnWindowAndClosingItPutsThePanelBack)
{
    Editor editor;
    editor.code->setFocus();
    Settle();

    editor.stage->Toggle(SagaEditor::PanelStage::Mode::FullScreen);
    Settle();
    ASSERT_EQ(editor.stage->CurrentMode(), SagaEditor::PanelStage::Mode::FullScreen);
    QWidget* screen = editor.stage->Stage();
    ASSERT_NE(screen, nullptr);
    EXPECT_TRUE(screen->isWindow());
    EXPECT_TRUE(screen->windowState().testFlag(Qt::WindowFullScreen));
    EXPECT_TRUE(screen->isAncestorOf(editor.code));
    EXPECT_FALSE(editor.window.isFullScreen()) << "the editor window stays as it was";

    // From full screen straight to the editor window, and back again.
    editor.stage->Show(SagaEditor::PanelStage::Mode::Expanded);
    Settle();
    EXPECT_EQ(editor.stage->CurrentMode(), SagaEditor::PanelStage::Mode::Expanded);
    EXPECT_EQ(editor.stage->Stage()->parentWidget(), &editor.window);
    editor.stage->Show(SagaEditor::PanelStage::Mode::FullScreen);
    Settle();
    ASSERT_NE(editor.stage->Stage(), nullptr);

    editor.stage->Stage()->close();
    Settle();
    EXPECT_EQ(editor.stage->CurrentMode(), SagaEditor::PanelStage::Mode::Docked);
    EXPECT_TRUE(editor.holder->isAncestorOf(editor.code));

    editor.stage->Toggle(SagaEditor::PanelStage::Mode::FullScreen);
    Settle();
    editor.stage->Toggle(SagaEditor::PanelStage::Mode::FullScreen);
    Settle();
    EXPECT_EQ(editor.stage->CurrentMode(), SagaEditor::PanelStage::Mode::Docked) << "the same button brings it back";
}

TEST(PanelStageTests, TheBarOverThePanelNamesItsFileAndAlwaysShowsTheWayOut)
{
    Editor editor;
    editor.stage->SetDetail(QStringLiteral("Scripts  \u203A  Door.cs"));
    editor.stage->Show(SagaEditor::PanelStage::Mode::FullScreen);
    Settle();
    QWidget* screen = editor.stage->Stage();
    ASSERT_NE(screen, nullptr);
    auto* detail = screen->findChild<QLabel*>(QStringLiteral("PanelStageDetail"));
    auto* exit = screen->findChild<QPushButton*>(QStringLiteral("PanelStageExit"));
    auto* other = screen->findChild<QToolButton*>(QStringLiteral("PanelStageSwitch"));
    ASSERT_TRUE(detail && exit && other);
    EXPECT_EQ(detail->text(), QStringLiteral("Scripts  \u203A  Door.cs"));
    EXPECT_EQ(exit->text(), QStringLiteral("Exit full screen"));
    EXPECT_TRUE(exit->isVisible());
    EXPECT_EQ(other->text(), QStringLiteral("Fill the window"));

    other->click();
    Settle();
    ASSERT_EQ(editor.stage->CurrentMode(), SagaEditor::PanelStage::Mode::Expanded);
    exit = editor.stage->Stage()->findChild<QPushButton*>(QStringLiteral("PanelStageExit"));
    ASSERT_NE(exit, nullptr);
    EXPECT_EQ(exit->text(), QStringLiteral("Back to the editor"));
    exit->click();
    Settle();
    EXPECT_EQ(editor.stage->CurrentMode(), SagaEditor::PanelStage::Mode::Docked);
    EXPECT_TRUE(editor.holder->isAncestorOf(editor.code));
}

TEST(PanelStageTests, EscGoesToThePanelFirstWhenItHasAUseForIt)
{
    Editor editor;
    editor.stage->keepsEscape = [&editor](QWidget* focus)
    { return focus == editor.filter && !editor.filter->text().isEmpty(); };
    editor.stage->Show(SagaEditor::PanelStage::Mode::Expanded);
    Settle();
    editor.filter->setText(QStringLiteral("Door"));
    editor.filter->setFocus();
    Settle();

    PressEscape(editor.filter);
    EXPECT_EQ(editor.stage->CurrentMode(), SagaEditor::PanelStage::Mode::Expanded)
        << "the filter had text, so Esc was the filter's";
    editor.filter->clear();
    PressEscape(editor.filter);
    EXPECT_EQ(editor.stage->CurrentMode(), SagaEditor::PanelStage::Mode::Docked);

    // Docked, Esc is the panel's own again.
    editor.code->setFocus();
    Settle();
    QKeyEvent override(QEvent::ShortcutOverride, Qt::Key_Escape, Qt::NoModifier);
    override.ignore();
    QApplication::sendEvent(editor.code, &override);
    EXPECT_FALSE(override.isAccepted());
}

TEST(PanelStageTests, ClosingThePanelWhileItFillsTheWindowUncoversTheScene)
{
    Editor editor;
    editor.stage->Show(SagaEditor::PanelStage::Mode::Expanded);
    Settle();
    editor.dock->close();
    Settle();
    EXPECT_EQ(editor.stage->CurrentMode(), SagaEditor::PanelStage::Mode::Docked);
    EXPECT_EQ(editor.stage->Stage(), nullptr);
}

TEST(PanelStageTests, ThePanelGoingAwayLeavesNothingOverTheEditor)
{
    Editor editor;
    editor.stage->Show(SagaEditor::PanelStage::Mode::Expanded);
    Settle();
    QPointer<QWidget> overlay = editor.stage->Stage();
    ASSERT_FALSE(overlay.isNull());
    delete editor.content;
    Settle();
    EXPECT_TRUE(overlay.isNull());
}

TEST(PanelStageTests, ThePanelShownOnItsOwnHasNoWindowToFill)
{
    (void)Application();
    auto holder = std::make_unique<QWidget>();
    auto* layout = new QVBoxLayout(holder.get());
    auto* content = new QPlainTextEdit(holder.get());
    layout->addWidget(content);
    auto* stage = new SagaEditor::PanelStage(holder.get(), layout, content, QStringLiteral("Code Box"));
    holder->show();
    Settle();
    stage->Show(SagaEditor::PanelStage::Mode::Expanded);
    EXPECT_EQ(stage->CurrentMode(), SagaEditor::PanelStage::Mode::Docked);
    stage->Show(SagaEditor::PanelStage::Mode::FullScreen);
    Settle();
    EXPECT_EQ(stage->CurrentMode(), SagaEditor::PanelStage::Mode::FullScreen);
    stage->Show(SagaEditor::PanelStage::Mode::Docked);
    Settle();
    EXPECT_TRUE(holder->isAncestorOf(content));
}

TEST(PanelStageTests, TheStripMakesTheZoneUnderTheSceneTaller)
{
    Editor editor;
    editor.window.resizeDocks({editor.dock}, {240}, Qt::Vertical);
    Settle();
    ASSERT_GT(editor.grip->height(), 0) << "a zone under the scene gets the strip";
    const int before = editor.dock->height();

    editor.grip->DragBy(200);
    Settle();
    EXPECT_GT(editor.dock->height(), before + 150);
    EXPECT_EQ(editor.grip->RequestedHeight(), before + 200);

    editor.grip->DragBy(-10000);
    Settle();
    EXPECT_EQ(editor.grip->RequestedHeight(), 120) << "never shorter than the strip and a few lines";

    bool doubleClicked = false;
    editor.grip->onDoubleClick = [&doubleClicked] { doubleClicked = true; };
    QMouseEvent click(QEvent::MouseButtonDblClick, QPointF(10, 2), QPointF(10, 2), Qt::LeftButton,
                      Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(editor.grip, &click);
    EXPECT_TRUE(doubleClicked);

    editor.window.addDockWidget(Qt::LeftDockWidgetArea, editor.dock);
    Settle();
    EXPECT_EQ(editor.grip->height(), 0) << "at the side the zone's own edge does it";
    editor.dock->setFloating(true);
    Settle();
    EXPECT_EQ(editor.grip->height(), 0);
}
