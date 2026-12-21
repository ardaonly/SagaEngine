// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Packages/PackagesPanelViewModel.h"

#include "SagaEditor/Packages/PackageAuthoring.h"

#include <algorithm>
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
        row.canEnable = !busy && !module.enabled;
        row.canDisable = !busy && module.enabled;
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
    return true;
}
}
