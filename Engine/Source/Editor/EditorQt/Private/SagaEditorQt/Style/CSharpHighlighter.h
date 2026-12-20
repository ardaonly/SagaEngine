// SPDX-License-Identifier: MPL-2.0
/// @file CSharpHighlighter.h
/// @brief The one set of C# colors in the editor, for the Code view and the
///        C# beside the blocks.
#pragma once

#include <QFont>
#include <QString>
#include <QSyntaxHighlighter>

#include <tuple>
#include <vector>

class QTextDocument;

namespace SagaEditor
{
/// Colors C# by its words as it is typed (keywords, types, calls, members,
/// numbers, text and comments), and by the script tool's classification of
/// each name once it arrives. Both use the same colors, so the code reads the
/// same whichever arrived last and wherever it is shown.
class CSharpCodeHighlighter final : public QSyntaxHighlighter
{
public:
    explicit CSharpCodeHighlighter(QTextDocument* document);

    /// Colors for a dark background; they are picked to read on it.
    void SetDark(bool dark);
    [[nodiscard]] bool Dark() const noexcept { return dark_; }

    /// Spans from the script tool: start, length and a kind such as
    /// "keyword", "class name" or "method name".
    void SetSemantic(std::vector<std::tuple<int, int, QString>> spans);
    void ClearSemantic();
    /// After a keystroke the old spans no longer line up with the text. The
    /// edited lines lose them as Qt repaints those lines; the rest keeps its
    /// colors until the next pass.
    void ForgetSemantic();

protected:
    void highlightBlock(const QString& text) override;

private:
    bool dark_ = false;
    bool semanticCurrent_ = false;
    std::vector<std::tuple<int, int, QString>> semantic_;
};

/// The editor's code font: JetBrains Mono, which ships with Saga, then the
/// system's own monospace fonts.
[[nodiscard]] QFont CodeFont(int pixels);
}
