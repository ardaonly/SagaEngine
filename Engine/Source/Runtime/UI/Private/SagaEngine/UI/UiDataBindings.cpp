// SPDX-License-Identifier: MPL-2.0
#include "UiDataBindings.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <string_view>
#include <type_traits>
#include <utility>

namespace SagaEngine::UI
{
namespace
{
bool Matches(UiDataType type, const UiDataValue& value)
{
    switch (type)
    {
    case UiDataType::Any: return true;
    case UiDataType::Bool: return std::holds_alternative<bool>(value);
    case UiDataType::Int32: return std::holds_alternative<std::int32_t>(value);
    case UiDataType::Double: return std::holds_alternative<double>(value);
    case UiDataType::String: return std::holds_alternative<std::string>(value);
    }
    return false;
}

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

std::string Format(std::string pattern, const UiDataValue& value)
{
    constexpr std::string_view token = "{value}";
    const auto text = ValueText(value);
    for (auto pos = pattern.find(token); pos != std::string::npos;
         pos = pattern.find(token, pos + text.size()))
        pattern.replace(pos, token.size(), text);
    return pattern;
}
} // namespace

bool UiDataBindings::Fail(UiBindingError error, const UiDataKey& key,
                          const UiScreenId& screen, const std::string& element)
{
    report.error = error;
    report.source = key;
    report.screen = screen;
    report.element = element;
    return false;
}

bool UiDataBindings::OwnsElement(const UiScreenId& screen, std::string_view element) const
{
    return std::any_of(fields_.begin(), fields_.end(), [&](const auto& item)
    {
        return item.screen == screen && item.element == element;
    });
}

std::size_t UiDataBindings::Index(const UiDataKey& key)
{
    for (std::size_t i = 0; i < sources_.size(); ++i)
        if (sources_[i].key == key) return i;
    sources_.push_back({key, std::nullopt});
    return sources_.size() - 1;
}

bool UiDataBindings::Configure(UiBindingSet set, const IUiScreenManager& screens)
{
    report = {};
    UiDataBindings next;
    next.ready = set.text.empty() && set.visibility.empty() && set.progress.empty();
    if (!next.ready && !set.read) return Fail(UiBindingError::MissingReader, {}, {});
    if (!next.ready) next.read_ = std::move(set.read);
    const auto snapshot = screens.Snapshot();
    const auto registered = [&](const UiScreenId& screen, bool visibility)
    {
        return std::any_of(snapshot.screens.begin(), snapshot.screens.end(), [&](const auto& entry)
        {
            return entry.screenId == screen && (!visibility || !entry.modal);
        });
    };
    const auto addField = [&](auto& item, UiDataType type, std::optional<std::string> format)
    {
        if (item.element.empty() || !registered(item.screen, false))
            return Fail(UiBindingError::InvalidTarget, item.source, item.screen, item.element);
        if (item.source.name.empty())
            return Fail(UiBindingError::InvalidSource, item.source, item.screen, item.element);
        if (next.OwnsElement(item.screen, item.element))
            return Fail(UiBindingError::DuplicateTarget, item.source, item.screen, item.element);
        const auto index = next.Index(item.source);
        next.fields_.push_back({std::move(item.screen), std::move(item.element),
                                type, std::move(format), index});
        return true;
    };
    for (auto& item : set.text)
        if (!addField(item, item.type, std::move(item.format))) return false;
    for (auto& item : set.progress)
        if (!addField(item, UiDataType::Double, std::nullopt)) return false;
    for (auto& item : set.visibility)
    {
        if (!registered(item.screen, true))
            return Fail(UiBindingError::InvalidTarget, item.source, item.screen);
        if (item.source.name.empty())
            return Fail(UiBindingError::InvalidSource, item.source, item.screen);
        if (std::any_of(next.visibility_.begin(), next.visibility_.end(),
                [&](const auto& other) { return item.screen == other.binding.screen; }))
            return Fail(UiBindingError::DuplicateTarget, item.source, item.screen);
        const auto index = next.Index(item.source);
        next.visibility_.push_back({std::move(item), index});
    }
    *this = std::move(next);
    return true;
}

bool UiDataBindings::Sample(std::size_t index, UiDataType type)
{
    auto& source = sources_[index];
    if (!source.sampled)
    {
        ++report.sourceReads;
        auto value = read_(source.key);
        if (!value)
        {
            report.error = UiBindingError::MissingValue;
            return false;
        }
        const auto* number = std::get_if<double>(&*value);
        if (number && !std::isfinite(*number))
        {
            report.error = UiBindingError::NonFiniteValue;
            return false;
        }
        // A failed update must leave every pending change eligible for retry.
        if (source.value != value)
        {
            source.dirty = true;
            source.value = std::move(value);
        }
        source.sampled = true;
    }
    if (Matches(type, *source.value)) return true;
    report.error = UiBindingError::TypeMismatch;
    return false;
}

bool UiDataBindings::Apply(IUiScreenManager& screens, IUiBackend& backend)
{
    report = {};
    if (sources_.empty()) return true;
    ready = false;
    for (auto& source : sources_) source.sampled = false;

    // Resolve every required value before changing the presentation.
    for (auto& target : visibility_)
    {
        const auto& b = target.binding;
        if (!Sample(target.source, b.equalsAny.empty() ? UiDataType::Bool : UiDataType::String))
            return Fail(report.error, b.source, b.screen);
        const auto& value = *sources_[target.source].value;
        target.show = b.equalsAny.empty() ? std::get<bool>(value) :
            std::find(b.equalsAny.begin(), b.equalsAny.end(), std::get<std::string>(value)) != b.equalsAny.end();
    }
    for (const auto& b : fields_)
    {
        if (!IsValid(screens.LoadedDocument(b.screen)) &&
            std::none_of(visibility_.begin(), visibility_.end(), [&](const auto& v)
                { return v.binding.screen == b.screen && v.show; }))
        {
            ++report.deferred;
            continue;
        }
        const auto& source = sources_[b.source];
        if (!Sample(b.source, b.type))
            return Fail(report.error, source.key, b.screen, b.element);
        if (!b.format)
        {
            const auto value = std::get<double>(*source.value);
            if (value < 0 || value > 1)
                return Fail(UiBindingError::ProgressOutOfRange, source.key, b.screen, b.element);
        }
    }
    for (const auto& target : visibility_)
    {
        const auto& b = target.binding;
        if (screens.WantsVisible(b.screen) == target.show) continue;
        const auto result = target.show ? screens.ShowScreen(b.screen) : screens.HideScreen(b.screen);
        if (!result.Succeeded()) return Fail(UiBindingError::VisibilityFailed, b.source, b.screen);
        ++report.visibilityChanges;
    }
    for (auto& target : fields_)
    {
        const auto document = screens.LoadedDocument(target.screen);
        const auto& source = sources_[target.source];
        if (!IsValid(document) || (!source.dirty && target.document == document)) continue;
        if (target.format)
        {
            if (!backend.SetDocumentElementText(document, target.element, Format(*target.format, *source.value)))
                return Fail(UiBindingError::TextWriteFailed, source.key, target.screen, target.element);
            ++report.textWrites;
        }
        else
        {
            if (!backend.SetDocumentProgress(document, target.element, std::get<double>(*source.value)))
                return Fail(UiBindingError::ProgressWriteFailed, source.key, target.screen, target.element);
            ++report.progressWrites;
        }
        target.document = document;
    }
    for (auto& source : sources_) source.dirty = false;
    ready = true;
    return true;
}
} // namespace SagaEngine::UI
