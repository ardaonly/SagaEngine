// SPDX-License-Identifier: MPL-2.0
/// @file CodeMinimap.h
/// @brief The whole file in miniature beside the code, as code editors show
///        it: each line a thin stroke in its colors, the part in view
///        marked, a click or drag scrolls there.

#pragma once

#include <QPointer>
#include <QWidget>

class QPlainTextEdit;

namespace SagaEditor
{

class CodeMinimap final : public QWidget
{
public:
    explicit CodeMinimap(QPlainTextEdit* editor, QWidget* parent = nullptr);

    [[nodiscard]] QSize sizeHint() const override;

    /// Height of one line in the map, in pixels.
    static constexpr int kLineHeight = 2;
    /// The first line of the file the map shows at its top: the map scrolls
    /// with the code once the file is taller than the map.
    [[nodiscard]] int FirstMappedLine() const;
    /// The file line under a point of the map.
    [[nodiscard]] int LineAt(int y) const;

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;

private:
    [[nodiscard]] int VisibleLines() const;
    void ScrollTo(int y);

    QPointer<QPlainTextEdit> editor_;
    bool dragging_ = false;
};

} // namespace SagaEditor
