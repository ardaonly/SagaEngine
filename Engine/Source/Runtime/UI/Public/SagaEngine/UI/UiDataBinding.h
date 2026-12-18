// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/UI/UiTypes.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace SagaEngine::UI
{
/// The host owns the state. A key is read at most once per UI update.
struct UiDataKey
{
    std::string scope;
    std::string name;
    // Identical field names on separate instances have independent snapshots.
    std::string instance{};
    bool operator==(const UiDataKey&) const = default;
};

using UiDataValue = std::variant<bool, std::int32_t, double, std::string>;
enum class UiDataType : std::uint8_t { Any, Bool, Int32, Double, String };

struct UiTextBinding
{
    UiScreenId screen;
    std::string element;
    UiDataKey source;
    std::string format = "{value}";
    UiDataType type = UiDataType::Any;
};

/// Bind a normalized Double to a progress indicator.
struct UiProgressBinding
{
    UiScreenId screen;
    std::string element;
    UiDataKey source;
};

struct UiVisibilityBinding
{
    UiScreenId screen;
    UiDataKey source;
    /// Empty selects a boolean source. Otherwise match an exact string in this list.
    std::vector<std::string> equalsAny;
};

struct UiBindingSet
{
    /// Read-only, synchronous. Return nullopt if the source is stale or unavailable.
    /// The reader must not mutate the UI. It is released on replacement or shutdown.
    std::function<std::optional<UiDataValue>(const UiDataKey&)> read;
    std::vector<UiTextBinding> text;
    std::vector<UiVisibilityBinding> visibility;
    std::vector<UiProgressBinding> progress;
};

enum class UiBindingError : std::uint8_t
{
    None, MissingReader, InvalidTarget, DuplicateTarget, InvalidSource,
    MissingValue, TypeMismatch, NonFiniteValue, VisibilityFailed, TextWriteFailed,
    ProgressOutOfRange, ProgressWriteFailed
};

struct UiBindingReport
{
    std::size_t sourceReads = 0;
    std::size_t textWrites = 0;
    std::size_t progressWrites = 0;
    std::size_t visibilityChanges = 0;
    std::size_t deferred = 0;
    UiBindingError error = UiBindingError::None;
    UiDataKey source;
    UiScreenId screen;
    std::string element;

    [[nodiscard]] bool Succeeded() const noexcept { return error == UiBindingError::None; }
};
} // namespace SagaEngine::UI
