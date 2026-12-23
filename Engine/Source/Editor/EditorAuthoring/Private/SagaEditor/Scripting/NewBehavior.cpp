// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Scripting/NewBehavior.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <string>
#include <utility>
#include <vector>

namespace SagaEditor
{
namespace
{
constexpr std::string_view kProjectPrefix = "behavior://project/";

bool IsLower(char c) { return c >= 'a' && c <= 'z'; }
bool IsUpper(char c) { return c >= 'A' && c <= 'Z'; }
bool IsDigit(char c) { return c >= '0' && c <= '9'; }
bool IsAlnum(char c) { return IsLower(c) || IsUpper(c) || IsDigit(c); }

/// The ASCII letter an accented Latin letter reads as, or 0.
char AsciiFor(char32_t codepoint)
{
    switch (codepoint)
    {
    case U'\u00E7': return 'c'; case U'\u00C7': return 'C';
    case U'\u011F': return 'g'; case U'\u011E': return 'G';
    case U'\u0131': return 'i'; case U'\u0130': return 'I';
    case U'\u00F6': return 'o'; case U'\u00D6': return 'O';
    case U'\u015F': return 's'; case U'\u015E': return 'S';
    case U'\u00FC': return 'u'; case U'\u00DC': return 'U';
    case U'\u00E1': case U'\u00E0': case U'\u00E2': case U'\u00E4': case U'\u00E3': case U'\u00E5': return 'a';
    case U'\u00C1': case U'\u00C0': case U'\u00C2': case U'\u00C4': case U'\u00C3': case U'\u00C5': return 'A';
    case U'\u00E9': case U'\u00E8': case U'\u00EA': case U'\u00EB': return 'e';
    case U'\u00C9': case U'\u00C8': case U'\u00CA': case U'\u00CB': return 'E';
    case U'\u00ED': case U'\u00EC': case U'\u00EE': case U'\u00EF': return 'i';
    case U'\u00CD': case U'\u00CC': case U'\u00CE': case U'\u00CF': return 'I';
    case U'\u00F3': case U'\u00F2': case U'\u00F4': case U'\u00F5': return 'o';
    case U'\u00D3': case U'\u00D2': case U'\u00D4': case U'\u00D5': return 'O';
    case U'\u00FA': case U'\u00F9': case U'\u00FB': return 'u';
    case U'\u00DA': case U'\u00D9': case U'\u00DB': return 'U';
    case U'\u00F1': return 'n'; case U'\u00D1': return 'N';
    case U'\u00FD': case U'\u00FF': return 'y'; case U'\u00DD': return 'Y';
    default: return 0;
    }
}

/// Typed UTF-8 as ASCII: accented letters lose their accent, anything else
/// that is not ASCII becomes a space.
std::string ToAscii(std::string_view text)
{
    std::string ascii;
    for (std::size_t index = 0; index < text.size();)
    {
        const auto lead = static_cast<unsigned char>(text[index]);
        std::size_t length = lead < 0x80 ? 1 : (lead >> 5) == 0x6 ? 2 : (lead >> 4) == 0xE ? 3 : (lead >> 3) == 0x1E ? 4 : 1;
        if (index + length > text.size()) length = 1;
        char32_t codepoint = length == 1 ? lead : length == 2 ? (lead & 0x1F) : length == 3 ? (lead & 0x0F) : (lead & 0x07);
        for (std::size_t part = 1; part < length; ++part)
            codepoint = (codepoint << 6) | (static_cast<unsigned char>(text[index + part]) & 0x3F);
        index += length;
        if (codepoint < 0x80) ascii.push_back(static_cast<char>(codepoint));
        else if (const char replacement = AsciiFor(codepoint)) ascii.push_back(replacement);
        else ascii.push_back(' ');
    }
    return ascii;
}

void AppendDash(std::string& builder)
{
    if (!builder.empty() && builder.back() != '-') builder.push_back('-');
}

/// BehaviorIdentity.Kebab for an ASCII identifier.
std::string Kebab(std::string_view identifier)
{
    std::string builder;
    for (std::size_t index = 0; index < identifier.size(); ++index)
    {
        const char current = identifier[index];
        if (!IsAlnum(current)) { AppendDash(builder); continue; }
        if (IsUpper(current) && index > 0)
        {
            const char previous = identifier[index - 1];
            const bool nextIsLower = index + 1 < identifier.size() && IsLower(identifier[index + 1]);
            if (IsLower(previous) || IsDigit(previous) || (IsUpper(previous) && nextIsLower))
                AppendDash(builder);
        }
        builder.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(current))));
    }
    while (!builder.empty() && builder.back() == '-') builder.pop_back();
    while (!builder.empty() && builder.front() == '-') builder.erase(builder.begin());
    return builder;
}
} // namespace

std::string BehaviorClassNameFromText(std::string_view typed)
{
    const auto ascii = ToAscii(typed);
    std::string name;
    bool wordStart = true;
    for (const char c : ascii)
    {
        if (!IsAlnum(c)) { wordStart = true; continue; }
        name.push_back(wordStart && IsLower(c) ? static_cast<char>(c - 'a' + 'A') : c);
        wordStart = false;
    }
    if (!name.empty() && IsDigit(name.front())) name = "Behavior" + name;
    return name;
}

std::string BehaviorIdFromClassName(std::string_view fullTypeName)
{
    std::string body;
    std::size_t start = 0;
    while (start <= fullTypeName.size())
    {
        const auto end = std::min(fullTypeName.find('.', start), fullTypeName.size());
        const auto segment = Kebab(fullTypeName.substr(start, end - start));
        if (!segment.empty())
        {
            if (!body.empty()) body.push_back('.');
            body += segment;
        }
        start = end + 1;
    }
    return body.empty() ? std::string{} : std::string(kProjectPrefix) + body;
}

namespace
{
/// Identifiers and single punctuation characters of C# source, with
/// comments, strings and character literals left out.
std::vector<std::string> CSharpTokens(std::string_view source)
{
    std::vector<std::string> tokens;
    std::size_t i = 0;
    const auto isIdent = [](char c) { return IsAlnum(c) || c == '_' || static_cast<unsigned char>(c) >= 0x80; };
    while (i < source.size())
    {
        const char c = source[i];
        if (c == '/' && i + 1 < source.size() && source[i + 1] == '/')
        {
            while (i < source.size() && source[i] != '\n') ++i;
            continue;
        }
        if (c == '/' && i + 1 < source.size() && source[i + 1] == '*')
        {
            const auto end = source.find("*/", i + 2);
            i = end == std::string_view::npos ? source.size() : end + 2;
            continue;
        }
        if (c == '"' || c == '\'')
        {
            ++i;
            while (i < source.size() && source[i] != c)
                i += source[i] == '\\' ? 2 : 1;
            ++i;
            continue;
        }
        if (isIdent(c))
        {
            const auto start = i;
            while (i < source.size() && isIdent(source[i])) ++i;
            tokens.emplace_back(source.substr(start, i - start));
            continue;
        }
        if (c == '.' || c == ';' || c == '{' || c == '}' || c == ':' || c == ',')
            tokens.emplace_back(1, c);
        ++i;
    }
    return tokens;
}
} // namespace

std::vector<std::string> BehaviorIdsDeclaredIn(std::string_view source)
{
    const auto tokens = CSharpTokens(source);
    std::vector<std::string> ids;
    std::string fileNamespace;
    // Block namespaces with the brace depth they opened at.
    std::vector<std::pair<std::string, int>> blockNamespaces;
    int depth = 0;
    for (std::size_t i = 0; i < tokens.size(); ++i)
    {
        const auto& token = tokens[i];
        if (token == "{") { ++depth; continue; }
        if (token == "}")
        {
            --depth;
            if (!blockNamespaces.empty() && blockNamespaces.back().second == depth)
                blockNamespaces.pop_back();
            continue;
        }
        if (token == "namespace")
        {
            std::string name;
            std::size_t j = i + 1;
            while (j < tokens.size() && tokens[j] != ";" && tokens[j] != "{")
                name += tokens[j++];
            if (j < tokens.size() && tokens[j] == ";")
                fileNamespace = name;
            else if (j < tokens.size())
            {
                blockNamespaces.emplace_back(name, depth);
                ++depth;
            }
            i = j;
            continue;
        }
        if (token != "class" || i + 1 >= tokens.size()) continue;
        const std::string className = tokens[i + 1];
        if (className.size() == 1 && !IsAlnum(className.front()) && className.front() != '_')
            continue;
        bool derivesFromBehavior = false;
        std::size_t j = i + 2;
        for (; j < tokens.size() && tokens[j] != "{" && tokens[j] != ";"; ++j)
        {
            if (tokens[j] == "where") break;
            if (tokens[j] == "SagaBehavior") derivesFromBehavior = true;
        }
        if (!derivesFromBehavior) continue;
        std::string fullName = fileNamespace;
        for (const auto& [name, unused] : blockNamespaces)
            fullName += (fullName.empty() ? "" : ".") + name;
        fullName += (fullName.empty() ? "" : ".") + className;
        if (auto id = BehaviorIdFromClassName(fullName); !id.empty())
            ids.push_back(std::move(id));
    }
    return ids;
}

std::vector<std::string> BehaviorIdsOfScript(std::string_view source, std::string_view fileStem)
{
    std::vector<std::string> ids;
    const auto add = [&ids](std::string id)
    {
        if (!id.empty() && std::find(ids.begin(), ids.end(), id) == ids.end()) ids.push_back(std::move(id));
    };
    constexpr std::string_view kAttribute = "SagaBehaviorModule(\"";
    for (auto at = source.find(kAttribute); at != std::string_view::npos; at = source.find(kAttribute, at + 1))
    {
        const auto start = at + kAttribute.size();
        const auto end = source.find('"', start);
        if (end != std::string_view::npos) add(std::string(source.substr(start, end - start)));
    }
    for (auto& id : BehaviorIdsDeclaredIn(source)) add(std::move(id));
    add(BehaviorIdFromClassName(fileStem));
    return ids;
}

NewBehaviorPlan PlanNewBehavior(std::string_view typed, std::string_view entityId)
{
    NewBehaviorPlan plan;
    plan.className = BehaviorClassNameFromText(typed);
    if (plan.className.empty()) return plan;
    plan.fileName = plan.className + ".cs";
    plan.behaviorModuleId = BehaviorIdFromClassName(plan.className);
    plan.attachmentId = "attachment://" + std::string(entityId) + "/" +
        plan.behaviorModuleId.substr(kProjectPrefix.size());
    return plan;
}

std::string NewBehaviorSource(std::string_view className)
{
    const std::string name(className);
    return
        "using SagaEngine.Scripting;\n"
        "\n"
        "public sealed class " + name + " : SagaBehavior\n"
        "{\n"
        "    public override void OnStart()\n"
        "    {\n"
        "        Log.Info(\"" + name + " started\");\n"
        "    }\n"
        "\n"
        "    public override void OnUpdate(float deltaTime)\n"
        "    {\n"
        "        // Turn the object a little every frame:\n"
        "        // Self.Rotate(0, 90 * deltaTime, 0);\n"
        "    }\n"
        "}\n";
}

std::string NewBehaviorAttachmentJson(const NewBehaviorPlan& plan)
{
    return nlohmann::json{
        {"type", "BehaviorAttachment"},
        {"attachmentId", plan.attachmentId},
        {"behaviorModuleId", plan.behaviorModuleId},
        {"enabled", true},
        {"instanceConfiguration", nlohmann::json::object()},
        {"requiredCapabilities", nlohmann::json::array()},
    }.dump();
}

} // namespace SagaEditor
