// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/UI/UiDataBinding.h"

#include <map>
#include <string>
#include <string_view>

namespace SagaEngine::UI
{
using UiMessages = std::map<std::string, std::map<std::string, std::string>>;
enum class UiTextStatus { Translated, Fallback, Missing };

struct UiTextResult
{
    std::string_view text;
    UiTextStatus status;
};

/// Borrow project-owned translations for one lookup. Keys and languages are case sensitive.
struct UiTextCatalogView
{
    const UiMessages& messages;
    std::string_view defaultLanguage;
    [[nodiscard]] UiTextResult Resolve(const std::string& key, std::string_view language) const;
};

/// Single pass. A parameter's contents are always literal, even when they contain tokens.
/// Numeric parameters also support {value:duration} and {value:singular|plural}.
[[nodiscard]] std::string FormatUiText(std::string_view pattern, const UiDataValue& value,
                                       std::string_view name = "value");
} // namespace SagaEngine::UI
