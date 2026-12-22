// SPDX-License-Identifier: MPL-2.0
/// @file BehaviorSettings.h
/// @brief A behavior's settings as its C# declares them: [SagaSetting]
///        fields, with their unit, range and default, so the Inspector can
///        show them in the creator's words and change them.

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace SagaEditor
{

/// One [SagaSetting] field of a behavior, such as
/// [SagaSetting("m", Min = 0, Max = 10)] public float OpeningDistance = 3;
struct BehaviorSetting
{
    std::string name;        ///< The field, "OpeningDistance": the key of an object's own value.
    std::string label;       ///< In words, "Opening distance".
    std::string type;        ///< float, double, int or string.
    std::string defaultText; ///< The default as written in the code, "3" or "2.5f".
    std::string unit;        ///< "m", "m/s"; empty when the number counts nothing.
    std::optional<double> min;
    std::optional<double> max;
    std::string description; ///< The field's /// summary, in one line.
    std::uint32_t line = 0;  ///< The line of the field, counted from 1.

    [[nodiscard]] bool Numeric() const noexcept { return type != "string"; }
    /// The default as a number; empty for text or a value the code computes.
    [[nodiscard]] std::optional<double> DefaultNumber() const;
    /// The default text without its quotes, for a text setting.
    [[nodiscard]] std::string DefaultString() const;
};

/// The [SagaSetting] fields of the behavior class in a C# file, in the order
/// they are written. Fields of another type than float, double, int or string
/// are left out, as the script tools refuse them.
[[nodiscard]] std::vector<BehaviorSetting> ReadBehaviorSettings(std::string_view source);

/// How C# writes a value for a field of this type: "3", "2.5f", "\"Hi\"".
[[nodiscard]] std::string BehaviorSettingLiteral(std::string_view type, double value);
[[nodiscard]] std::string BehaviorSettingLiteral(std::string_view type, std::string_view text);

/// The source with the setting's default changed to the literal; empty when
/// the field is not found.
[[nodiscard]] std::optional<std::string> WithBehaviorSettingDefault(std::string_view source,
                                                                    std::string_view name,
                                                                    std::string_view literal);

} // namespace SagaEditor
