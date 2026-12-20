// SPDX-License-Identifier: MPL-2.0
/// @file CSharpHighlighter.cpp
/// @brief The one set of C# colors in the editor.

#include "SagaEditorQt/Style/CSharpHighlighter.h"

#include <QColor>
#include <QRegularExpression>
#include <QSet>
#include <QTextCharFormat>

#include <algorithm>

namespace SagaEditor
{
namespace
{
enum class Role { Keyword, Call, Type, Member, Number, Text, Comment };

QColor RoleColor(Role role, bool dark)
{
    // The block categories' own colors: purple keywords as Control, blue
    // calls as Motion. Each light color reads at 4.5:1 or better on white.
    switch (role)
    {
    case Role::Keyword: return QColor(dark ? "#C58AE5" : "#9333C4");
    case Role::Call: return QColor(dark ? "#67AEF5" : "#1F63D6");
    case Role::Type: return QColor(dark ? "#E2BE7A" : "#946200");
    case Role::Member: return QColor(dark ? "#E07F88" : "#C23A4B");
    case Role::Number: return QColor(dark ? "#D9A066" : "#B45B0A");
    case Role::Text: return QColor(dark ? "#9BC57E" : "#3E8A2E");
    case Role::Comment: return QColor(dark ? "#6A6D73" : "#8A8A85");
    }
    return {};
}
} // namespace

CSharpCodeHighlighter::CSharpCodeHighlighter(QTextDocument* document) : QSyntaxHighlighter(document) {}

void CSharpCodeHighlighter::SetDark(bool dark)
{
    if (dark_ == dark) return;
    dark_ = dark;
    rehighlight();
}

void CSharpCodeHighlighter::SetSemantic(std::vector<std::tuple<int, int, QString>> spans)
{
    semantic_ = std::move(spans);
    semanticCurrent_ = true;
    rehighlight();
}

void CSharpCodeHighlighter::ClearSemantic()
{
    semantic_.clear();
    semanticCurrent_ = false;
    rehighlight();
}

void CSharpCodeHighlighter::ForgetSemantic()
{
    semantic_.clear();
    semanticCurrent_ = false;
}

void CSharpCodeHighlighter::highlightBlock(const QString& text)
{
    const auto paint = [this](qsizetype start, qsizetype length, Role role)
    {
        QTextCharFormat format;
        format.setForeground(RoleColor(role, dark_));
        setFormat(static_cast<int>(start), static_cast<int>(length), format);
    };
    static const QSet<QString> keywords = {
        QStringLiteral("public"), QStringLiteral("private"), QStringLiteral("protected"),
        QStringLiteral("internal"), QStringLiteral("override"), QStringLiteral("virtual"),
        QStringLiteral("abstract"), QStringLiteral("partial"), QStringLiteral("record"),
        QStringLiteral("struct"), QStringLiteral("enum"), QStringLiteral("interface"),
        QStringLiteral("void"), QStringLiteral("class"), QStringLiteral("sealed"), QStringLiteral("static"),
        QStringLiteral("readonly"), QStringLiteral("const"), QStringLiteral("var"), QStringLiteral("new"),
        QStringLiteral("return"), QStringLiteral("if"), QStringLiteral("else"), QStringLiteral("for"),
        QStringLiteral("foreach"), QStringLiteral("in"), QStringLiteral("while"), QStringLiteral("do"),
        QStringLiteral("break"), QStringLiteral("continue"), QStringLiteral("true"), QStringLiteral("false"),
        QStringLiteral("null"), QStringLiteral("this"), QStringLiteral("base"), QStringLiteral("using"),
        QStringLiteral("namespace"), QStringLiteral("float"), QStringLiteral("int"), QStringLiteral("long"),
        QStringLiteral("bool"), QStringLiteral("string"), QStringLiteral("double"), QStringLiteral("byte"),
        QStringLiteral("char"), QStringLiteral("object"), QStringLiteral("uint"), QStringLiteral("ulong"),
        QStringLiteral("async"), QStringLiteral("await"), QStringLiteral("is"), QStringLiteral("as"),
        QStringLiteral("not"), QStringLiteral("and"), QStringLiteral("or"), QStringLiteral("with"),
        QStringLiteral("switch"), QStringLiteral("case"), QStringLiteral("default"), QStringLiteral("out"),
        QStringLiteral("ref"), QStringLiteral("get"), QStringLiteral("set"), QStringLiteral("init"),
        QStringLiteral("typeof"), QStringLiteral("nameof"), QStringLiteral("try"), QStringLiteral("catch"),
        QStringLiteral("finally"), QStringLiteral("throw")};
    static const QRegularExpression identifier(QStringLiteral("\\b[A-Za-z_][A-Za-z0-9_]*\\b"));
    static const QRegularExpression number(QStringLiteral("\\b\\d+(\\.\\d+)?[fFdDmMuUlL]?\\b"));
    static const QRegularExpression string(QStringLiteral("\\$?@?\"(?:[^\"\\\\]|\\\\.)*\"|'(?:[^'\\\\]|\\\\.)'"));
    for (auto words = identifier.globalMatch(text); words.hasNext();)
    {
        const auto match = words.next();
        const auto word = match.captured();
        auto after = match.capturedEnd();
        while (after < text.size() && text[after].isSpace()) ++after;
        const bool call = after < text.size() && text[after] == QLatin1Char('(');
        const bool member = match.capturedStart() > 0 && text[match.capturedStart() - 1] == QLatin1Char('.');
        if (keywords.contains(word)) paint(match.capturedStart(), match.capturedLength(), Role::Keyword);
        else if (call) paint(match.capturedStart(), match.capturedLength(), Role::Call);
        else if (word[0].isUpper() && !member) paint(match.capturedStart(), match.capturedLength(), Role::Type);
        else if (member) paint(match.capturedStart(), match.capturedLength(), Role::Member);
    }
    for (auto numbers = number.globalMatch(text); numbers.hasNext();)
    {
        const auto match = numbers.next();
        paint(match.capturedStart(), match.capturedLength(), Role::Number);
    }
    // The script tool knows what each name is, such as a type that looks
    // like a call; its kinds take the same colors.
    if (semanticCurrent_)
    {
        const auto blockStart = currentBlock().position();
        const auto blockEnd = blockStart + text.size();
        for (const auto& [start, length, kind] : semantic_)
        {
            const auto end = start + length;
            if (end <= blockStart || start >= blockEnd) continue;
            Role role;
            if (kind.contains(QStringLiteral("keyword"))) role = Role::Keyword;
            else if (kind.contains(QStringLiteral("class")) || kind.contains(QStringLiteral("struct")) ||
                     kind.contains(QStringLiteral("interface")) || kind.contains(QStringLiteral("enum name")) ||
                     kind.contains(QStringLiteral("record")) || kind.contains(QStringLiteral("type parameter")))
                role = Role::Type;
            else if (kind.contains(QStringLiteral("method"))) role = Role::Call;
            else if (kind.contains(QStringLiteral("property")) || kind.contains(QStringLiteral("field")))
                role = Role::Member;
            else if (kind.contains(QStringLiteral("number"))) role = Role::Number;
            else continue;
            const auto clippedStart = std::max<qsizetype>(start, blockStart);
            const auto clippedEnd = std::min<qsizetype>(end, blockEnd);
            paint(clippedStart - blockStart, clippedEnd - clippedStart, role);
        }
    }
    // Text and comments last: nothing inside them is code.
    for (auto strings = string.globalMatch(text); strings.hasNext();)
    {
        const auto match = strings.next();
        paint(match.capturedStart(), match.capturedLength(), Role::Text);
    }
    qsizetype comment = -1;
    bool quoted = false;
    for (qsizetype index = 0; index + 1 < text.size(); ++index)
    {
        if (text[index] == QLatin1Char('"') && (index == 0 || text[index - 1] != QLatin1Char('\\'))) quoted = !quoted;
        if (!quoted && text[index] == QLatin1Char('/') && text[index + 1] == QLatin1Char('/'))
        {
            comment = index;
            break;
        }
    }
    if (comment >= 0) paint(comment, text.size() - comment, Role::Comment);
}

QFont CodeFont(int pixels)
{
    QFont font;
    font.setFamilies({QStringLiteral("JetBrains Mono"), QStringLiteral("Cascadia Mono"), QStringLiteral("Consolas"),
        QStringLiteral("Menlo"), QStringLiteral("DejaVu Sans Mono")});
    font.setStyleHint(QFont::Monospace);
    font.setFixedPitch(true);
    font.setPixelSize(pixels);
    return font;
}
}
