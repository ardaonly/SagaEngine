// SPDX-License-Identifier: MPL-2.0

#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace SagaEditor
{
class PackageStateCatalog;
class ProjectReadinessSession;

struct PackagesPanelRow final
{
    std::string packageId;
    std::string version;
    std::string module;
    std::string state;
    std::string runtimeReadiness;
    std::string capabilities;
    std::string license;
    std::string trust;
    bool canEnable = false;
    bool canDisable = false;
    bool enabled = false;
    bool required = false;
    std::string origin;
    /// Package ids this one builds on, and those that brought it in.
    std::vector<std::string> dependsOn;
    std::vector<std::string> requiredBy;
    std::vector<std::string> previewBlockApiIds;
    std::string localSourceHash;
    /// "high" or "low" for a project code package; empty for built-ins,
    /// whose level is in their module name.
    std::string level;
    std::string displayName;
    std::string description;
    std::string example;
    std::string codeNamespace;
    /// Public commands the module adds, or -1 when unknown.
    int commands = -1;

    bool operator==(const PackagesPanelRow&) const = default;
};

/// One package as the library shows it. Its face is the module a creator
/// adds the easy way; the deeper modules give more control (low level
/// first) and stay out of sight until someone opens them.
struct PackagesPanelEntry final
{
    std::string packageId;
    std::size_t face = 0;            ///< Index into Rows().
    std::vector<std::size_t> deeper; ///< Indexes into Rows(), low level first.

    bool operator==(const PackagesPanelEntry&) const = default;
};

class PackagesPanelViewModel final
{
public:
    /// Returns true only when the projected rows or their availability changed.
    bool Refresh(const PackageStateCatalog& catalog,
        const ProjectReadinessSession& readiness);
    [[nodiscard]] const std::vector<PackagesPanelRow>& Rows() const noexcept
    { return rows_; }
    /// The rows grouped by package, in the order of Rows(). Project data
    /// keeps one entry per module: each one is its own data set.
    [[nodiscard]] const std::vector<PackagesPanelEntry>& Entries() const noexcept
    { return entries_; }
    [[nodiscard]] bool BusyOrUnavailable() const noexcept
    { return busyOrUnavailable_; }
    /// True for a module named "<name>.lowlevel".
    [[nodiscard]] static bool IsLowLevel(const std::string& module);
    /// True for a low level row: a code package says so, a built-in is named so.
    [[nodiscard]] static bool IsLowLevel(const PackagesPanelRow& row);
    /// Game basics is not a package to add or remove: every game has it, so
    /// the library leaves it out.
    [[nodiscard]] static bool IsCore(const std::string& packageId);

private:
    void Group();

    std::vector<PackagesPanelRow> rows_;
    std::vector<PackagesPanelEntry> entries_;
    bool busyOrUnavailable_ = true;
};
}
