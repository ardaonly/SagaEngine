// SPDX-License-Identifier: MPL-2.0
/// @file CodeMinimapTests.cpp
/// @brief The file in miniature follows the code and scrolls it.

#include "SagaEditorQt/Panels/CodeMinimap.h"

#include <gtest/gtest.h>

#include <QApplication>
#include <QHBoxLayout>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QScrollBar>

namespace
{
QApplication& Application()
{
    static int argc = 1;
    static char name[] = "CodeMinimapTests";
    static char* argv[] = {name, nullptr};
    static auto* app = []
    {
        if (auto* existing = qobject_cast<QApplication*>(QCoreApplication::instance())) return existing;
        qputenv("QT_QPA_PLATFORM", "offscreen");
        return new QApplication(argc, argv);
    }();
    return *app;
}

QString Lines(int count)
{
    QString text;
    for (int line = 1; line <= count; ++line) text += QStringLiteral("    int value%1 = %1;\n").arg(line);
    return text;
}
} // namespace

TEST(CodeMinimapTests, AShortFileFitsTheMapAndAClickScrollsTheCode)
{
    (void)Application();
    QWidget row;
    auto* layout = new QHBoxLayout(&row);
    auto* editor = new QPlainTextEdit(&row);
    editor->setLineWrapMode(QPlainTextEdit::NoWrap);
    auto* map = new SagaEditor::CodeMinimap(editor, &row);
    layout->addWidget(editor, 1);
    layout->addWidget(map);
    row.resize(800, 400);
    editor->setPlainText(Lines(150));
    row.show();
    QApplication::processEvents();

    ASSERT_GE(map->height(), 300);
    EXPECT_EQ(map->FirstMappedLine(), 0) << "150 lines at two pixels each fit the map";
    EXPECT_EQ(map->LineAt(0), 0);
    EXPECT_EQ(map->LineAt(2 * 100), 100);

    QMouseEvent press(QEvent::MouseButtonPress, QPointF(20, 200), QPointF(20, 200), Qt::LeftButton,
                      Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(map, &press);
    QMouseEvent release(QEvent::MouseButtonRelease, QPointF(20, 200), QPointF(20, 200), Qt::LeftButton,
                        Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(map, &release);
    const int top = editor->verticalScrollBar()->value();
    EXPECT_GT(top, 50) << "line 100 comes into view";
    EXPECT_LT(top, 100);
    EXPECT_FALSE(map->grab().isNull());
}

TEST(CodeMinimapTests, ALongFileSlidesWithTheCode)
{
    (void)Application();
    QWidget row;
    auto* layout = new QHBoxLayout(&row);
    auto* editor = new QPlainTextEdit(&row);
    editor->setLineWrapMode(QPlainTextEdit::NoWrap);
    auto* map = new SagaEditor::CodeMinimap(editor, &row);
    layout->addWidget(editor, 1);
    layout->addWidget(map);
    row.resize(800, 300);
    editor->setPlainText(Lines(2000));
    row.show();
    QApplication::processEvents();

    EXPECT_EQ(map->FirstMappedLine(), 0);
    QScrollBar* bar = editor->verticalScrollBar();
    bar->setValue(bar->maximum());
    QApplication::processEvents();
    const int shown = map->height() / SagaEditor::CodeMinimap::kLineHeight;
    EXPECT_EQ(map->FirstMappedLine(), 2001 - shown) << "at the end the map shows the end";
    EXPECT_EQ(map->LineAt(map->height() - 1), 2000);
}
