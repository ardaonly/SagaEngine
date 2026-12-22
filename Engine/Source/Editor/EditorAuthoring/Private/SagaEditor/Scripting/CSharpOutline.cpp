// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Scripting/CSharpOutline.h"

#include <algorithm>
#include <array>
#include <cctype>

namespace SagaEditor
{
namespace
{
bool IdentifierCharacter(char character)
{
    return std::isalnum(static_cast<unsigned char>(character)) || character == '_';
}

/// The code of a file with comments, strings and characters blanked out,
/// line breaks kept, so braces and words can be read safely.
std::string CodeOnly(std::string_view source)
{
    std::string code(source);
    enum class In { Code, LineComment, BlockComment, String, Verbatim, Character } in = In::Code;
    for (std::size_t index = 0; index < code.size(); ++index)
    {
        const char character = code[index];
        const char next = index + 1 < code.size() ? code[index + 1] : '\0';
        auto blank = [&](std::size_t at) { if (code[at] != '\n') code[at] = ' '; };
        switch (in)
        {
        case In::Code:
            if (character == '/' && next == '/') { in = In::LineComment; blank(index); }
            else if (character == '/' && next == '*') { in = In::BlockComment; blank(index); blank(index + 1); ++index; }
            else if (character == '@' && next == '"') { in = In::Verbatim; blank(index); blank(index + 1); ++index; }
            else if (character == '"') { in = In::String; blank(index); }
            else if (character == '\'') { in = In::Character; blank(index); }
            break;
        case In::LineComment:
            if (character == '\n') in = In::Code; else blank(index);
            break;
        case In::BlockComment:
            if (character == '*' && next == '/') { blank(index); blank(index + 1); ++index; in = In::Code; }
            else blank(index);
            break;
        case In::String:
        case In::Character:
            if (character == '\\') { blank(index); if (index + 1 < code.size()) blank(++index); }
            else if ((in == In::String && character == '"') || (in == In::Character && character == '\''))
            { blank(index); in = In::Code; }
            else if (character == '\n') in = In::Code; // An unclosed string ends with its line.
            else blank(index);
            break;
        case In::Verbatim:
            if (character == '"' && next == '"') { blank(index); blank(index + 1); ++index; }
            else if (character == '"') { blank(index); in = In::Code; }
            else blank(index);
            break;
        }
    }
    return code;
}

std::vector<std::string> Words(std::string_view text)
{
    std::vector<std::string> words;
    for (std::size_t index = 0; index < text.size();)
    {
        if (!IdentifierCharacter(text[index])) { ++index; continue; }
        const auto start = index;
        while (index < text.size() && IdentifierCharacter(text[index])) ++index;
        words.emplace_back(text.substr(start, index - start));
    }
    return words;
}

bool OneOf(std::string_view word, std::initializer_list<std::string_view> list)
{
    return std::find(list.begin(), list.end(), word) != list.end();
}

/// Words that start a statement, never a member's name.
bool Statement(std::string_view word)
{
    return OneOf(word, {"if", "else", "for", "foreach", "while", "do", "switch", "case", "return", "new",
                        "using", "namespace", "lock", "catch", "try", "finally", "throw", "yield",
                        "await", "default", "base", "this", "typeof", "nameof", "sizeof"});
}

/// The last identifier before `at` in the text, skipping generic arguments.
std::string NameBefore(std::string_view text, std::size_t at)
{
    std::size_t end = at;
    while (end > 0 && std::isspace(static_cast<unsigned char>(text[end - 1]))) --end;
    if (end > 0 && text[end - 1] == '>')
    {
        int depth = 0;
        while (end > 0)
        {
            --end;
            if (text[end] == '>') ++depth;
            else if (text[end] == '<' && --depth == 0) break;
        }
        while (end > 0 && std::isspace(static_cast<unsigned char>(text[end - 1]))) --end;
    }
    std::size_t start = end;
    while (start > 0 && IdentifierCharacter(text[start - 1])) --start;
    return std::string(text.substr(start, end - start));
}

/// "float deltaTime, int count = 2" -> "float, int".
std::string ParameterTypes(std::string_view parameters)
{
    std::string types;
    std::size_t start = 0;
    int depth = 0;
    auto add = [&](std::string_view parameter)
    {
        if (const auto equals = parameter.find('='); equals != std::string_view::npos)
            parameter = parameter.substr(0, equals);
        auto words = std::string(parameter);
        // Drop the parameter's own name: the last word.
        while (!words.empty() && std::isspace(static_cast<unsigned char>(words.back()))) words.pop_back();
        std::size_t cut = words.size();
        while (cut > 0 && IdentifierCharacter(words[cut - 1])) --cut;
        std::string type = words.substr(0, cut);
        // Collapse runs of spaces.
        std::string clean;
        for (const char character : type)
        {
            if (std::isspace(static_cast<unsigned char>(character)))
            { if (!clean.empty() && clean.back() != ' ') clean += ' '; }
            else clean += character;
        }
        while (!clean.empty() && clean.back() == ' ') clean.pop_back();
        if (clean.empty()) return;
        for (const auto modifier : {"this ", "ref ", "out ", "in ", "params "})
            if (clean.rfind(modifier, 0) == 0) clean.erase(0, std::char_traits<char>::length(modifier));
        if (!types.empty()) types += ", ";
        types += clean;
    };
    for (std::size_t index = 0; index < parameters.size(); ++index)
    {
        const char character = parameters[index];
        if (character == '<' || character == '[' || character == '(') ++depth;
        else if (character == '>' || character == ']' || character == ')') --depth;
        else if (character == ',' && depth == 0)
        {
            add(parameters.substr(start, index - start));
            start = index + 1;
        }
    }
    add(parameters.substr(start));
    return types;
}

/// One declaration between the end of the last one and a '{', ';' or
/// '=>' at the level of a type's body (or of the file).
void ReadDeclaration(std::string_view text, std::uint32_t line, std::uint32_t depth, bool inType,
                     std::vector<CSharpSymbol>& symbols, bool& opensType)
{
    opensType = false;
    // Attributes, such as [SagaSetting("m")], come before the declaration.
    std::string declaration(text);
    for (;;)
    {
        auto start = declaration.find_first_not_of(" \t\r\n");
        if (start == std::string::npos || declaration[start] != '[') break;
        int nesting = 0;
        std::size_t end = start;
        for (; end < declaration.size(); ++end)
        {
            if (declaration[end] == '[') ++nesting;
            else if (declaration[end] == ']' && --nesting == 0) break;
        }
        if (end >= declaration.size()) return;
        declaration.erase(0, end + 1);
    }
    const auto words = Words(declaration);
    if (words.empty() || OneOf(words.front(), {"using", "namespace", "get", "set", "init", "add", "remove"}))
        return;
    for (std::size_t index = 0; index + 1 < words.size(); ++index)
    {
        if (!OneOf(words[index], {"class", "struct", "interface", "enum", "record"})) continue;
        opensType = true;
        CSharpSymbol symbol;
        symbol.kind = CSharpSymbolKind::Type;
        // "record struct Point" names the type after both words.
        auto name = words[index + 1];
        if (words[index] == "record" && OneOf(name, {"class", "struct"}) && index + 2 < words.size())
            name = words[index + 2];
        symbol.name = name;
        symbol.label = name;
        symbol.line = line;
        symbol.depth = depth;
        symbols.push_back(std::move(symbol));
        return;
    }
    if (!inType || Statement(words.front())) return;
    const auto open = declaration.find('(');
    const auto equals = declaration.find('=');
    const bool method = open != std::string::npos && (equals == std::string::npos || open < equals);
    CSharpSymbol symbol;
    symbol.line = line;
    symbol.depth = depth;
    if (method)
    {
        symbol.kind = CSharpSymbolKind::Method;
        symbol.name = NameBefore(declaration, open);
        if (symbol.name.empty() || Statement(symbol.name)) return;
        int nesting = 0;
        std::size_t close = open;
        for (; close < declaration.size(); ++close)
        {
            if (declaration[close] == '(') ++nesting;
            else if (declaration[close] == ')' && --nesting == 0) break;
        }
        const auto parameters = std::string_view(declaration).substr(open + 1,
            close > open ? close - open - 1 : 0);
        symbol.label = symbol.name + "(" + ParameterTypes(parameters) + ")";
    }
    else
    {
        const auto end = equals == std::string::npos ? declaration.size() : equals;
        symbol.name = NameBefore(declaration, end);
        // A field needs a type before its name: "float speed", not "speed".
        if (symbol.name.empty() || Words(std::string_view(declaration).substr(0, end)).size() < 2) return;
        if (Statement(symbol.name) || OneOf(symbol.name, {"get", "set"})) return;
        symbol.label = symbol.name;
    }
    symbols.push_back(std::move(symbol));
}
} // namespace

std::vector<CSharpSymbol> ReadCSharpOutline(std::string_view source)
{
    const auto code = CodeOnly(source);
    std::vector<CSharpSymbol> symbols;
    // What each open brace is: a type's body, a namespace, or anything else
    // (a method, property or statement), whose inside is not read.
    enum class Scope { Namespace, Type, Other };
    std::vector<Scope> scopes;
    std::uint32_t typeDepth = 0;
    std::string pending;
    std::uint32_t pendingLine = 0;
    std::uint32_t line = 1;
    auto readable = [&] { return scopes.empty() || scopes.back() != Scope::Other; };
    auto inType = [&] { return !scopes.empty() && scopes.back() == Scope::Type; };
    auto flush = [&](char end) -> Scope
    {
        Scope opened = Scope::Other;
        if (!readable()) { pending.clear(); return opened; }
        const auto words = Words(pending);
        if (end == '{' && !words.empty() && words.front() == "namespace")
            opened = Scope::Namespace;
        else if (!pending.empty())
        {
            bool type = false;
            const auto before = symbols.size();
            ReadDeclaration(pending, pendingLine, typeDepth, inType(), symbols, type);
            if (type) opened = Scope::Type;
            // A property: a name followed by { get; set; } or => value.
            else if (symbols.size() > before && symbols.back().kind == CSharpSymbolKind::Field &&
                     (end == '{' || end == '>') && pending.find('=') == std::string::npos)
                symbols.back().kind = CSharpSymbolKind::Property;
        }
        pending.clear();
        return opened;
    };
    for (std::size_t index = 0; index < code.size(); ++index)
    {
        const char character = code[index];
        if (character == '\n') { ++line; if (!pending.empty()) pending += ' '; continue; }
        if (!readable())
        {
            if (character == '{') scopes.push_back(Scope::Other);
            else if (character == '}') scopes.pop_back();
            continue;
        }
        if (character == '{')
        {
            const auto opened = flush('{');
            scopes.push_back(opened);
            if (opened == Scope::Type) ++typeDepth;
            continue;
        }
        if (character == '}')
        {
            pending.clear();
            if (!scopes.empty())
            {
                if (scopes.back() == Scope::Type && typeDepth > 0) --typeDepth;
                scopes.pop_back();
            }
            continue;
        }
        if (character == ';') { (void)flush(';'); continue; }
        if (character == '=' && index + 1 < code.size() && code[index + 1] == '>')
        {
            // An expression body: read the declaration, skip to its ';'.
            (void)flush('>');
            int nesting = 0;
            for (++index; index < code.size(); ++index)
            {
                if (code[index] == '\n') ++line;
                else if (code[index] == '(' || code[index] == '{') ++nesting;
                else if (code[index] == ')' || code[index] == '}') --nesting;
                else if (code[index] == ';' && nesting <= 0) break;
            }
            continue;
        }
        if (pending.empty())
        {
            if (std::isspace(static_cast<unsigned char>(character))) continue;
            pendingLine = line;
        }
        // An attribute on its own line belongs to the declaration under it,
        // which is where the list should take the creator.
        if (character != '[' && pending.find_first_not_of(" \t") != std::string::npos)
        {
            const auto trimmed = pending.substr(pending.find_first_not_of(" \t"));
            int nesting = 0;
            bool onlyAttributes = !trimmed.empty() && trimmed.front() == '[';
            for (const char seen : trimmed)
            {
                if (seen == '[') ++nesting;
                else if (seen == ']') --nesting;
                else if (nesting == 0 && !std::isspace(static_cast<unsigned char>(seen))) { onlyAttributes = false; break; }
            }
            if (onlyAttributes && nesting == 0 && !std::isspace(static_cast<unsigned char>(character)))
                pendingLine = line;
        }
        pending += character;
    }
    return symbols;
}

} // namespace SagaEditor
