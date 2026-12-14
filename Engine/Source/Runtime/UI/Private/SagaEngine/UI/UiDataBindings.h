// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/UI/UiDataBinding.h"
#include "SagaEngine/UI/IUiScreenManager.h"

namespace SagaEngine::UI
{
class UiDataBindings final
{
public:
    bool Configure(UiBindingSet set, const IUiScreenManager& screens);
    bool Apply(IUiScreenManager& screens, IUiBackend& backend);
    bool OwnsElement(const UiScreenId& screen, std::string_view element) const;
    UiBindingReport report;
    bool ready = true;

private:
    struct Source
    {
        UiDataKey key;
        std::optional<UiDataValue> value;
        bool dirty = true;
        bool sampled = false;
    };
    struct FieldTarget
    {
        UiScreenId screen;
        std::string element;
        UiDataType type;
        // An absent format denotes normalized progress. An empty format is still text.
        std::optional<std::string> format;
        std::size_t source;
        UiDocumentHandle document = UiDocumentHandle::kInvalid;
    };
    struct VisibilityTarget
    {
        UiVisibilityBinding binding;
        std::size_t source;
        bool show = false;
    };
    std::size_t Index(const UiDataKey& key);
    bool Sample(std::size_t index, UiDataType type);
    bool Fail(UiBindingError error, const UiDataKey& key, const UiScreenId& screen,
              const std::string& element = {});

    decltype(UiBindingSet::read) read_;
    std::vector<Source> sources_;
    std::vector<FieldTarget> fields_;
    std::vector<VisibilityTarget> visibility_;
};
} // namespace SagaEngine::UI
