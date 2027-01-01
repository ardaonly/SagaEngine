// SPDX-License-Identifier: MPL-2.0
/// @file BehaviorBlocksCanvasTestsSupport.h
/// @brief The fixtures and helpers the tests split out of BehaviorBlocksCanvasTests.cpp share.

#pragma once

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

namespace BehaviorBlocksCanvasTestsSupport
{
inline QApplication& Application()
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

template <typename T> inline T* Find(QWidget& root, const QString& name)
{
    return root.findChild<T*>(name);
}

inline std::vector<QFrame*> Frames(QWidget& root, const char* name)
{
    std::vector<QFrame*> frames;
    for (auto* frame : root.findChildren<QFrame*>(QString::fromLatin1(name))) frames.push_back(frame);
    return frames;
}

inline bool HasLabel(QWidget& root, const QString& text)
{
    for (auto* label : root.findChildren<QLabel*>())
        if (label->text() == text) return true;
    return false;
}

} // namespace BehaviorBlocksCanvasTestsSupport
