// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <string>
#include <string_view>

namespace SagaEditor
{
enum class ModelReader { Glb, Obj };
enum class ModelContent { Scene, GeometryOnly };

/// The prefix is persistent project data. It must not depend on a UI label.
struct ModelFormat
{
    static constexpr std::size_t kIdDigits = 32;

    std::string_view extension;
    std::string_view label;
    std::string_view idPrefix;
    ModelReader reader;
    ModelContent content;

    [[nodiscard]] std::string SourceId(std::string_view digest) const
    {
        return std::string(idPrefix).append(digest.substr(0, kIdDigits));
    }
};

/// Only formats with a built-in reader belong here. Archives contain models
/// and PNG files enter the separate sprite importer.
inline constexpr std::array kModelFormats{
    ModelFormat{".glb", "GLB", "glb.", ModelReader::Glb, ModelContent::Scene},
    ModelFormat{".obj", "OBJ", "obj.", ModelReader::Obj, ModelContent::GeometryOnly},
};

/// Match the last extension of a UTF-8 file name, independent of the locale.
[[nodiscard]] inline const ModelFormat* ModelFormatForFile(std::string_view name)
{
    const auto dot = name.rfind('.');
    if (dot == 0 || dot == std::string_view::npos) return nullptr;
    const auto extension = name.substr(dot);
    const auto matches = [](char ch, char expected)
    {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch + ('a' - 'A'));
        return ch == expected;
    };
    for (const auto& format : kModelFormats)
        if (std::ranges::equal(extension, format.extension, matches)) return &format;
    return nullptr;
}

[[nodiscard]] inline const ModelFormat* ModelFormatForId(std::string_view id)
{
    for (const auto& format : kModelFormats)
        if (id.starts_with(format.idPrefix) && id.size() == format.idPrefix.size() + ModelFormat::kIdDigits &&
            id.find_first_not_of("0123456789abcdef", format.idPrefix.size()) == std::string_view::npos)
            return &format;
    return nullptr;
}
} // namespace SagaEditor
