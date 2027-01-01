// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Packages/PackagesPanelViewModel.h"

#include "SagaEditor/Packages/PackageAuthoring.h"

#include <algorithm>
#include <string_view>
#include <tuple>

namespace SagaEditor
{
bool PackagesPanelViewModel::Refresh(const PackageStateCatalog& catalog,
    const ProjectReadinessSession& readiness)
{
    const bool busy = !readiness.PackagePaletteAvailable();
    const auto& modules = catalog.Modules();
    std::vector<PackagesPanelRow> next;
    next.reserve(modules.size());
    for (const auto& module : modules)
    {
        PackagesPanelRow row;
        row.packageId = module.packageId;
        row.version = module.version;
        row.module = module.module;
        row.state = module.enabled ? "Enabled" : "Available";
        row.runtimeReadiness = module.runtimeReadiness;
        for (std::size_t index = 0; index < module.capabilities.size(); ++index)
        {
            if (index != 0) row.capabilities += ", ";
            row.capabilities += module.capabilities[index];
        }
        row.license = module.license;
        row.trust = module.trust;
        row.enabled = module.enabled;
        row.origin = module.origin;
        row.dependsOn = module.dependsOn;
        row.requiredBy = module.requiredBy;
        row.previewBlockApiIds = module.previewBlockApiIds;
        row.required = std::find(module.artifactKinds.begin(), module.artifactKinds.end(),
            "managedReference") != module.artifactKinds.end();
        row.localSourceHash = module.localSourceHash;
        row.level = module.level;
        row.displayName = module.displayName;
        row.description = module.description;
        row.example = module.example;
        row.codeNamespace = module.codeNamespace;
        row.commands = module.commands;
        const bool available = !busy && module.CanChange();
        row.canEnable = available && !module.enabled;
        // A package another one builds on leaves with that one, not alone.
        row.canDisable = available && module.enabled && !row.required && row.requiredBy.empty();
        next.push_back(std::move(row));
    }
    // Catalogs often arrive in display order. Avoid sorting them again on idle polls.
    if (busy == busyOrUnavailable_ && next == rows_) return false;
    std::sort(next.begin(), next.end(),
        [](const auto& left, const auto& right)
        {
            return std::tie(left.packageId, left.module) <
                std::tie(right.packageId, right.module);
        });
    if (busy == busyOrUnavailable_ && next == rows_) return false;
    busyOrUnavailable_ = busy;
    rows_.swap(next);
    Group();
    return true;
}

bool PackagesPanelViewModel::IsLowLevel(const std::string& module)
{
    constexpr std::string_view suffix = ".lowlevel";
    return module == "lowlevel" ||
        (module.size() > suffix.size() && module.compare(module.size() - suffix.size(), suffix.size(), suffix) == 0);
}

bool PackagesPanelViewModel::IsLowLevel(const PackagesPanelRow& row)
{
    return row.level.empty() ? IsLowLevel(row.module) : row.level == "low";
}

bool PackagesPanelViewModel::IsCore(const std::string& packageId)
{
    return packageId == "com.saga.gameplay.foundation";
}

void PackagesPanelViewModel::Group()
{
    entries_.clear();
    constexpr std::string_view high = ".highlevel";
    const auto isHigh = [&](const PackagesPanelRow& row)
    {
        if (!row.level.empty()) return row.level == "high";
        const auto& module = row.module;
        return module.size() > high.size() &&
            module.compare(module.size() - high.size(), high.size(), high) == 0;
    };
    for (std::size_t first = 0; first < rows_.size();)
    {
        std::size_t end = first + 1;
        while (end < rows_.size() && rows_[end].packageId == rows_[first].packageId) ++end;
        if (IsCore(rows_[first].packageId))
        {
            first = end;
            continue;
        }
        if (rows_[first].trust == "ProjectLocalData")
        {
            for (auto i = first; i < end; ++i) entries_.push_back({rows_[i].packageId, i, {}});
            first = end;
            continue;
        }
        // The easy way in: the high level module, else the first one that
        // is not low level, else whatever the package has.
        std::size_t face = end;
        for (auto i = first; i < end && face == end; ++i)
            if (isHigh(rows_[i])) face = i;
        for (auto i = first; i < end && face == end; ++i)
            if (!IsLowLevel(rows_[i])) face = i;
        if (face == end) face = first;
        PackagesPanelEntry entry{rows_[first].packageId, face, {}};
        for (auto i = first; i < end; ++i)
            if (i != face && IsLowLevel(rows_[i])) entry.deeper.push_back(i);
        for (auto i = first; i < end; ++i)
            if (i != face && !IsLowLevel(rows_[i])) entry.deeper.push_back(i);
        entries_.push_back(std::move(entry));
        first = end;
    }
}
}
