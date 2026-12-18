// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/UI/UiTextCatalog.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <type_traits>

namespace SagaEngine::UI
{
UiTextResult UiTextCatalogView::Resolve(const std::string& key, std::string_view language) const
{
    const auto entry = messages.find(key);
    if (entry == messages.end()) return {{}, UiTextStatus::Missing};
    if (language.empty()) language = defaultLanguage;
    std::string_view fallback;
    for (const auto& [locale, text] : entry->second)
    {
        if (locale == language) return {text, UiTextStatus::Translated};
        if (locale == defaultLanguage) fallback = text;
    }
    return {fallback, fallback.empty() ? UiTextStatus::Missing : UiTextStatus::Fallback};
}

namespace
{
std::string ValueText(const UiDataValue& value)
{
    return std::visit([](const auto& item) -> std::string
    {
        using T = std::decay_t<decltype(item)>;
        if constexpr (std::is_same_v<T, bool>) return item ? "true" : "false";
        else if constexpr (std::is_same_v<T, std::string>) return item;
        else if constexpr (std::is_same_v<T, double>)
        {
            // Preserve the runtime's six fractional digits without locale-dependent separators.
            char buffer[330];
            auto end = std::to_chars(buffer, buffer + sizeof(buffer), item,
                                     std::chars_format::fixed, 6).ptr;
            while (end > buffer && end[-1] == '0') --end;
            if (end > buffer && end[-1] == '.') --end;
            return std::string(buffer, end);
        }
        else return std::to_string(item);
    }, value);
}

std::optional<double> Number(const UiDataValue& value)
{
    if (const auto* integer = std::get_if<std::int32_t>(&value)) return *integer;
    if (const auto* real = std::get_if<double>(&value); real && std::isfinite(*real)) return *real;
    return std::nullopt;
}

std::string Duration(double seconds)
{
    // Countdown clocks must not display zero before the timer expires.
    const auto total = static_cast<std::uint32_t>(std::clamp(std::ceil(seconds), 0.0, double(UINT32_MAX)));
    auto minutes = std::to_string(total / 60);
    if (minutes.size() < 2) minutes.insert(0, "0");
    return minutes + (total % 60 < 10 ? ":0" : ":") + std::to_string(total % 60);
}
} // namespace

std::string FormatUiText(std::string_view pattern, const UiDataValue& value, std::string_view name)
{
    if (pattern == "{value}" && name == "value") return ValueText(value);
    std::string output;
    const auto number = Number(value);
    while (!pattern.empty())
    {
        const auto start = pattern.find('{');
        if (start == pattern.npos) break;
        output.append(pattern.substr(0, start));
        pattern.remove_prefix(start);
        const auto end = pattern.find('}');
        if (end == pattern.npos) break;
        const auto token = pattern.substr(1, end - 1);
        const auto colon = token.find(':');
        const auto spec = colon == token.npos ? std::string_view{} : token.substr(colon + 1);
        const auto split = spec.find('|');
        if (token == name)
            output += ValueText(value);
        else if (number && token.substr(0, colon) == name && spec == "duration")
            output += Duration(*number);
        else if (number && token.substr(0, colon) == name && split != spec.npos)
            output.append(std::abs(*number) == 1 ? spec.substr(0, split) : spec.substr(split + 1));
        else
            output.append(pattern.substr(0, end + 1));
        pattern.remove_prefix(end + 1);
    }
    output.append(pattern);
    return output;
}
} // namespace SagaEngine::UI
