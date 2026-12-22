// SPDX-License-Identifier: MPL-2.0
/// @file BehaviorSettings.cpp
/// @brief Reads and rewrites [SagaSetting] fields in a behavior's C#.

#include "SagaEditor/Scripting/BehaviorSettings.h"

#include <cctype>
#include <charconv>
#include <cmath>
#include <regex>
#include <sstream>

namespace SagaEditor
{
namespace
{
std::string Trim(std::string_view text)
{
    const auto first = text.find_first_not_of(" \t\r");
    if (first == std::string_view::npos) return {};
    const auto last = text.find_last_not_of(" \t\r");
    return std::string(text.substr(first, last - first + 1));
}

/// "OpeningDistance" reads "Opening distance".
std::string Words(std::string_view name)
{
    std::string words;
    for (std::size_t index = 0; index < name.size(); ++index)
    {
        const auto character = static_cast<unsigned char>(name[index]);
        if (character == '_')
        {
            if (!words.empty() && words.back() != ' ') words += ' ';
            continue;
        }
        const bool upper = std::isupper(character) != 0;
        const bool wordStart = upper && index > 0 &&
            (std::islower(static_cast<unsigned char>(name[index - 1])) ||
             (index + 1 < name.size() && std::islower(static_cast<unsigned char>(name[index + 1]))));
        if (wordStart && !words.empty() && words.back() != ' ') words += ' ';
        words += words.empty() ? static_cast<char>(std::toupper(character))
                               : static_cast<char>(upper && wordStart ? std::tolower(character) : character);
    }
    return words;
}

std::optional<double> Number(std::string_view text)
{
    auto value = Trim(text);
    if (!value.empty() && (value.back() == 'f' || value.back() == 'F' || value.back() == 'd' ||
                           value.back() == 'D' || value.back() == 'm' || value.back() == 'M'))
        value.pop_back();
    if (value.empty()) return std::nullopt;
    double number = 0;
    const char* begin = value.data();
    if (*begin == '+') ++begin;
    const auto [end, error] = std::from_chars(begin, value.data() + value.size(), number);
    if (error != std::errc{} || end != value.data() + value.size()) return std::nullopt;
    return number;
}

/// The arguments of [SagaSetting(...)]: the unit, then Min = and Max =.
void ReadAttribute(const std::string& arguments, BehaviorSetting& setting)
{
    static const std::regex unit(R"re(^\s*"((?:[^"\\]|\\.)*)")re");
    static const std::regex named(R"re(\b(Min|Max)\s*=\s*([-+]?[0-9][0-9_.eE+-]*[fFdDmM]?))re");
    std::smatch match;
    if (std::regex_search(arguments, match, unit)) setting.unit = match[1].str();
    for (auto it = std::sregex_iterator(arguments.begin(), arguments.end(), named);
         it != std::sregex_iterator(); ++it)
    {
        const auto value = Number((*it)[2].str());
        if (!value) continue;
        if ((*it)[1].str() == "Min") setting.min = value;
        else setting.max = value;
    }
}

std::string Summary(const std::vector<std::string>& comment)
{
    std::string text;
    for (const auto& line : comment)
    {
        if (!text.empty()) text += ' ';
        text += line;
    }
    text = std::regex_replace(text, std::regex("<[^>]*>"), "");
    std::string single;
    for (const char character : text)
        if (!(character == ' ' && (single.empty() || single.back() == ' '))) single += character;
    return Trim(single);
}
} // namespace

std::optional<double> BehaviorSetting::DefaultNumber() const
{
    return Numeric() ? Number(defaultText.empty() ? std::string_view("0") : defaultText) : std::nullopt;
}

std::string BehaviorSetting::DefaultString() const
{
    const auto text = Trim(defaultText);
    if (text.size() >= 2 && text.front() == '"' && text.back() == '"')
    {
        std::string unquoted;
        for (std::size_t index = 1; index + 1 < text.size(); ++index)
        {
            if (text[index] == '\\' && index + 2 < text.size()) ++index;
            unquoted += text[index];
        }
        return unquoted;
    }
    return {};
}

std::vector<BehaviorSetting> ReadBehaviorSettings(std::string_view source)
{
    static const std::regex attribute(R"re(\[\s*(?:SagaEngine\.Scripting\.)?SagaSetting(?:Attribute)?\s*(?:\(([^)\]]*)\))?[^\]]*\])re");
    static const std::regex field(
        R"re(^\s*public\s+(float|double|int|string|System\.Single|System\.Double|System\.Int32|System\.String)\s+([A-Za-z_][A-Za-z0-9_]*)\s*(?:=\s*([^;]+))?;)re");
    std::vector<BehaviorSetting> settings;
    std::vector<std::string> comment;
    std::optional<BehaviorSetting> pending;
    std::istringstream stream{std::string(source)};
    std::uint32_t number = 0;
    for (std::string line; std::getline(stream, line);)
    {
        ++number;
        auto text = Trim(line);
        if (text.rfind("///", 0) == 0)
        {
            if (!pending) comment.push_back(Trim(std::string_view(text).substr(3)));
            continue;
        }
        std::smatch match;
        if (std::regex_search(text, match, attribute))
        {
            BehaviorSetting setting;
            ReadAttribute(match[1].matched ? match[1].str() : std::string{}, setting);
            setting.description = Summary(comment);
            pending = std::move(setting);
            comment.clear();
            text = Trim(std::string(match.suffix()));
            if (text.empty()) continue;
        }
        if (pending && std::regex_search(text, match, field))
        {
            auto type = match[1].str();
            if (type == "System.Single") type = "float";
            else if (type == "System.Double") type = "double";
            else if (type == "System.Int32") type = "int";
            else if (type == "System.String") type = "string";
            pending->type = type;
            pending->name = match[2].str();
            pending->label = Words(pending->name);
            pending->defaultText = match[3].matched ? Trim(match[3].str()) : std::string{};
            pending->line = number;
            settings.push_back(std::move(*pending));
            pending.reset();
            continue;
        }
        // Another attribute between the setting and its field keeps it waiting.
        if (pending && !text.empty() && text.front() == '[') continue;
        if (!text.empty() && text.rfind("//", 0) != 0)
        {
            pending.reset();
            comment.clear();
        }
    }
    return settings;
}

std::string BehaviorSettingLiteral(std::string_view type, double value)
{
    if (type == "int" || type == "System.Int32")
        return std::to_string(static_cast<long long>(std::llround(value)));
    char buffer[64];
    const auto [end, error] = std::to_chars(buffer, buffer + sizeof(buffer), value);
    std::string text = error == std::errc{} ? std::string(buffer, end) : std::to_string(value);
    // A whole number needs no suffix in a float field; a fraction does.
    const bool whole = std::floor(value) == value && std::fabs(value) < 1.0e15;
    if (whole) return text;
    return (type == "float" || type == "System.Single") ? text + "f" : text;
}

std::string BehaviorSettingLiteral(std::string_view, std::string_view text)
{
    std::string literal = "\"";
    for (const char character : text)
    {
        if (character == '"' || character == '\\') literal += '\\';
        if (character == '\n') { literal += "\\n"; continue; }
        literal += character;
    }
    return literal + "\"";
}

std::optional<std::string> WithBehaviorSettingDefault(std::string_view source, std::string_view name,
                                                      std::string_view literal)
{
    const std::string text(source);
    const std::regex field(R"re((public\s+(?:float|double|int|string|System\.Single|System\.Double|System\.Int32|System\.String)\s+)re" +
                           std::string(name) + R"re(\b)(\s*=\s*[^;]+)?;)re");
    std::smatch match;
    if (!std::regex_search(text, match, field)) return std::nullopt;
    const auto start = static_cast<std::size_t>(match.position(0));
    std::string replaced = text.substr(0, start);
    replaced += match[1].str() + " = " + std::string(literal) + ";";
    replaced += text.substr(start + static_cast<std::size_t>(match.length(0)));
    return replaced;
}

} // namespace SagaEditor
