// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Packages/PackageAuthoring.h"

#include "SagaEngine/Core/Platform/ErrorText.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <openssl/sha.h>
#include <iomanip>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>

namespace SagaEditor
{
namespace
{
using Json = nlohmann::json;

std::string NormalizeLf(std::string_view bytes)
{
    std::string normalized;
    normalized.reserve(bytes.size());
    for (std::size_t index = 0; index < bytes.size(); ++index)
    {
        if (bytes[index] == '\r' && index + 1 < bytes.size() &&
            bytes[index + 1] == '\n')
            continue;
        normalized.push_back(bytes[index]);
    }
    return normalized;
}

std::size_t SkipString(std::string_view bytes, std::size_t start)
{
    for (std::size_t index = start + 1; index < bytes.size(); ++index)
    {
        if (bytes[index] == '\\') ++index;
        else if (bytes[index] == '"') return index + 1;
    }
    return std::string_view::npos;
}

std::size_t Matching(std::string_view bytes, std::size_t start,
    char open, char close)
{
    int depth = 0;
    for (std::size_t index = start; index < bytes.size(); ++index)
    {
        if (bytes[index] == '"')
        {
            index = SkipString(bytes, index);
            if (index == std::string_view::npos) return index;
            --index;
            continue;
        }
        if (bytes[index] == open) ++depth;
        else if (bytes[index] == close && --depth == 0) return index;
    }
    return std::string_view::npos;
}

std::size_t FindProperty(std::string_view bytes, std::string_view name,
    std::size_t begin, std::size_t end)
{
    // The complete document has already parsed. Only match a direct member,
    // even if an extension contains a nested member of the same name.
    int depth = 0;
    auto result = std::string_view::npos;
    for (auto index = begin; index < end; ++index)
    {
        const char ch = bytes[index];
        if (ch == '{' || ch == '[') ++depth;
        else if (ch == '}' || ch == ']') --depth;
        else if (ch == '"')
        {
            const auto after = SkipString(bytes, index);
            if (after == std::string_view::npos) return after;
            const auto colon = bytes.find_first_not_of(" \t\r\n", after);
            if (depth == 1 && colon < end && bytes[colon] == ':' &&
                Json::parse(bytes.substr(index, after - index)) == std::string(name))
            {
                if (result != std::string_view::npos) return std::string_view::npos;
                result = colon + 1;
            }
            index = after - 1;
        }
    }
    return result;
}

template <typename T>
void SortUnique(std::vector<T>& values)
{
    std::sort(values.begin(), values.end());
    values.erase(std::unique(values.begin(), values.end()), values.end());
}

std::string Sha256(std::string_view bytes)
{
    unsigned char digest[SHA256_DIGEST_LENGTH]{};
    SHA256(reinterpret_cast<const unsigned char*>(bytes.data()), bytes.size(), digest);
    std::ostringstream output;
    output << "sha256:" << std::hex << std::setfill('0');
    for (const auto value : digest) output << std::setw(2) << static_cast<int>(value);
    return output.str();
}

std::string TransactionId()
{
    return "package-review-" + std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count());
}

bool SameCapture(const PackageWorkflowCapture& left,
    const PackageWorkflowCapture& right)
{
    return left.manifestBytes == right.manifestBytes &&
        left.lockBytes == right.lockBytes &&
        left.sourceInventoryHash == right.sourceInventoryHash &&
        left.generationId == right.generationId &&
        left.generationHash == right.generationHash &&
        left.graphHash == right.graphHash &&
        left.ownershipCatalogHash == right.ownershipCatalogHash &&
        left.projectHash == right.projectHash &&
        left.manifestHash == right.manifestHash &&
        left.lockHash == right.lockHash &&
        left.generationManifestHash == right.generationManifestHash &&
        left.referenceInventoryHash == right.referenceInventoryHash &&
        left.savedSources == right.savedSources &&
        left.references == right.references &&
        left.derivedStateCurrent == right.derivedStateCurrent;
}

// Enabled flags may change in the candidate, but package contents may not.
bool MatchLocalInputs(const std::vector<PackageCatalogModule>& inputs,
    const PackageStateCatalog& catalog)
{
    for (const auto& input : inputs)
    {
        const auto* current = catalog.Find(input.packageId, input.module);
        if (!input.IsLocal() || !current || current->IsLocalData() != input.IsLocalData() ||
            current->IsLocalCode() != input.IsLocalCode() ||
            !current->offline || current->version != input.version ||
            current->localSourceHash != input.localSourceHash)
            return false;
    }
    return true;
}
}

DependencyIntentEditResult DependencyIntentEditor::Edit(
    std::string_view manifestBytes, std::string_view packageId,
    std::string_view moduleId, PackageModuleOperation operation,
    std::string_view catalogVersion, std::string_view catalogSource,
    const std::vector<std::string>& permissions)
{
    if (!catalogSource.empty() && (catalogVersion.empty() ||
        catalogSource != "local:Packages/" + std::string(packageId)))
        return {DependencyIntentEditStatus::Invalid,
            "Project.PackageTransaction.SourceMismatch",
            "Expected the matching project-local package source.", {}};
    if (packageId.empty() || moduleId.empty())
        return {DependencyIntentEditStatus::Invalid,
            "Project.PackageTransaction.InvalidIntent",
            "Package and module identities are required.", {}};
    auto bytes = NormalizeLf(manifestBytes);
    Json document;
    try { document = Json::parse(bytes); }
    catch (const std::exception& exception)
    {
        return {DependencyIntentEditStatus::Invalid,
            "Project.PackageTransaction.InvalidManifest", exception.what(), {}};
    }
    if (!document.is_object() || (document.contains("dependencies") &&
        !document["dependencies"].is_array()))
        return {DependencyIntentEditStatus::Invalid,
            "Project.PackageTransaction.InvalidManifest",
            "Expected a project object with an optional dependencies array.", {}};

    const auto insertDependency = [&](std::size_t position, bool newArray,
                                      bool needsComma) -> DependencyIntentEditResult
    {
        if (operation != PackageModuleOperation::Enable || catalogVersion.empty())
            return {DependencyIntentEditStatus::Invalid,
                "Project.PackageTransaction.PackageNotFound",
                "Adding a dependency requires a current catalog version.", {}};
        Json dependency = {{"modules", Json::array({std::string(moduleId)})},
            {"packageId", std::string(packageId)}, {"version", std::string(catalogVersion)}};
        if (!catalogSource.empty()) dependency["source"] = std::string(catalogSource);
        // The person saw these permissions in the review before confirming.
        if (!permissions.empty()) dependency["permissions"] = permissions;
        std::string addition = needsComma ? "," : "";
        if (newArray) addition += "\"dependencies\":[";
        addition += dependency.dump();
        if (newArray) addition += "]";
        bytes.insert(position, addition);
        return {DependencyIntentEditStatus::Changed, {}, {}, std::move(bytes)};
    };
    if (!document.contains("dependencies"))
        return insertDependency(bytes.rfind('}'), true, !document.empty());

    const auto dependenciesValue = FindProperty(
        bytes, "dependencies", 0, bytes.size());
    const auto arrayStart = dependenciesValue == std::string::npos
        ? std::string::npos : bytes.find('[', dependenciesValue);
    const auto arrayEnd = arrayStart == std::string::npos
        ? std::string::npos : Matching(bytes, arrayStart, '[', ']');
    if (arrayEnd == std::string::npos)
        return {DependencyIntentEditStatus::Invalid,
            "Project.PackageTransaction.IntentSpanMissing",
            "The dependency token span could not be located.", {}};

    const auto& dependencies = document.at("dependencies");
    std::size_t objectStart = std::string::npos;
    std::size_t objectEnd = std::string::npos;
    auto cursor = arrayStart + 1;
    for (const auto& dependency : dependencies)
    {
        const auto start = bytes.find_first_not_of(" \t\r\n,", cursor);
        if (start >= arrayEnd || bytes[start] != '{' || !dependency.is_object() ||
            !dependency.contains("packageId") || !dependency.at("packageId").is_string())
            return {DependencyIntentEditStatus::Invalid,
                "Project.PackageTransaction.InvalidManifest",
                "Every dependency must have a package identity.", {}};
        const auto end = Matching(bytes, start, '{', '}');
        if (end >= arrayEnd || FindProperty(bytes, "packageId", start, end + 1) ==
            std::string::npos)
            return {DependencyIntentEditStatus::Invalid,
                "Project.PackageTransaction.IntentSpanMissing",
                "Cannot identify a unique dependency token.", {}};
        cursor = end + 1;
        if (dependency.at("packageId") != std::string(packageId)) continue;
        if (objectStart != std::string::npos)
            return {DependencyIntentEditStatus::Invalid,
                "Project.PackageTransaction.DuplicateDependency",
                "The project lists this package more than once.", {}};
        if (!catalogVersion.empty() && (FindProperty(bytes, "version", start, cursor) ==
            std::string::npos || dependency.at("version") != std::string(catalogVersion)))
            return {DependencyIntentEditStatus::Invalid,
                "Project.PackageTransaction.VersionMismatch",
                "The catalog does not match the project's pinned version.", {}};
        if (dependency.contains("source") != !catalogSource.empty() ||
            (!catalogSource.empty() &&
                (FindProperty(bytes, "source", start, cursor) == std::string::npos ||
                 dependency.at("source") != std::string(catalogSource))))
            return {DependencyIntentEditStatus::Invalid,
                "Project.PackageTransaction.SourceMismatch",
                "Refresh the catalog before changing a dependency from another source.", {}};
        if (!dependency.contains("modules") || !dependency.at("modules").is_array())
            return {DependencyIntentEditStatus::Invalid,
                "Project.PackageTransaction.InvalidModules",
                "A dependency must contain a module array.", {}};
        objectStart = start;
        objectEnd = cursor;
    }
    if (objectStart == std::string::npos)
        return insertDependency(cursor, false, !dependencies.empty());

    const auto modulesValue = FindProperty(
        bytes, "modules", objectStart, objectEnd);
    const auto modulesStart = modulesValue == std::string::npos
        ? std::string::npos : bytes.find('[', modulesValue);
    const auto modulesEnd = modulesStart == std::string::npos
        ? std::string::npos : Matching(bytes, modulesStart, '[', ']');
    if (modulesEnd == std::string::npos || modulesEnd >= objectEnd)
        return {DependencyIntentEditStatus::Invalid,
            "Project.PackageTransaction.ModuleSpanMissing",
            "The exact module token span could not be located.", {}};

    std::vector<std::string> modules;
    try
    {
        modules = Json::parse(bytes.substr(
            modulesStart, modulesEnd - modulesStart + 1))
            .get<std::vector<std::string>>();
    }
    catch (const std::exception& exception)
    {
        return {DependencyIntentEditStatus::Invalid,
            "Project.PackageTransaction.InvalidModules", exception.what(), {}};
    }
    const auto found = std::find(modules.begin(), modules.end(), moduleId);
    if ((operation == PackageModuleOperation::Enable && found != modules.end()) ||
        (operation == PackageModuleOperation::Disable && found == modules.end()))
        return {DependencyIntentEditStatus::NoChanges, {}, {}, bytes};
    if (operation == PackageModuleOperation::Enable)
        modules.emplace_back(moduleId);
    else
        modules.erase(found);
    if (modules.empty())
    {
        if (catalogVersion.empty())
            return {DependencyIntentEditStatus::Invalid,
                "Project.PackageTransaction.EmptyDependency",
                "Removing the last module requires a current catalog version.", {}};
        // Consume one adjacent separator, leaving every sibling intact.
        const auto next = bytes.find_first_not_of(" \t\r\n", objectEnd);
        const auto previous = bytes.find_last_not_of(" \t\r\n", objectStart - 1);
        if (next < arrayEnd && bytes[next] == ',')
            objectEnd = next + 1;
        else if (previous != std::string::npos && bytes[previous] == ',')
            objectStart = previous;
        bytes.erase(objectStart, objectEnd - objectStart);
        return {DependencyIntentEditStatus::Changed, {}, {}, std::move(bytes)};
    }
    SortUnique(modules);
    const auto replacement = Json(modules).dump();
    bytes.replace(modulesStart, modulesEnd - modulesStart + 1, replacement);
    return {DependencyIntentEditStatus::Changed, {}, {}, std::move(bytes)};
}

bool PackageCatalogModule::IsLocalData() const
{
    return trust == "ProjectLocalData" && runtimeReadiness == "DataOnly" &&
        !packageId.empty() && packageId != "com.saga" && !packageId.starts_with("com.saga.") &&
        origin == "local:Packages/" + packageId &&
        localSourceHash.size() == 71 && localSourceHash.starts_with("sha256:") &&
        localSourceHash.find_first_not_of("0123456789abcdef", 7) == std::string::npos &&
        artifactKinds.size() == 1 && artifactKinds.front() == "localData" &&
        apiSurfaces.empty() && blocksSurfaces.empty() && previewBlockApiIds.empty() &&
        capabilities.empty();
}

bool PackageCatalogModule::IsLocalCode() const
{
    const bool knownPermissions = std::all_of(capabilities.begin(), capabilities.end(),
        [](const std::string& permission)
        { return permission == "files" || permission == "network" || permission == "reflection"; });
    return trust == "ProjectLocalCode" && runtimeReadiness == "SourceBacked" &&
        (level == "high" || level == "low") && !codeNamespace.empty() &&
        !packageId.empty() && packageId != "com.saga" && !packageId.starts_with("com.saga.") &&
        origin == "local:Packages/" + packageId &&
        localSourceHash.size() == 71 && localSourceHash.starts_with("sha256:") &&
        localSourceHash.find_first_not_of("0123456789abcdef", 7) == std::string::npos &&
        artifactKinds.size() == 1 && artifactKinds.front() == "managedSource" &&
        apiSurfaces.empty() && blocksSurfaces.empty() && previewBlockApiIds.empty() &&
        knownPermissions;
}

bool PackageCatalogModule::CanChange() const
{
    return offline && !version.empty() && !module.empty() &&
        ((trust == "TrustedEngineDistribution" && localSourceHash.empty()) || IsLocal());
}

bool PackageStateCatalog::LoadInspection(
    std::string_view bytes, std::string& diagnostic)
{
    try
    {
        const auto value = Json::parse(bytes);
        if (value.at("schemaVersion").get<int>() != 1 ||
            value.at("status").get<std::string>() != "Passed" ||
            !value.at("offline").get<bool>())
            throw std::runtime_error(
                "Package inspection is not a verified offline schema v1 report.");
        std::vector<PackageCatalogModule> candidate;
        for (const auto& row : value.at("modules"))
        {
            PackageCatalogModule module;
            module.packageId = row.at("packageId").get<std::string>();
            module.version = row.at("version").get<std::string>();
            module.module = row.at("module").get<std::string>();
            module.enabled = row.at("enabled").get<bool>();
            module.runtimeReadiness =
                row.at("runtimeReadiness").get<std::string>();
            module.artifactKinds =
                row.at("artifactKinds").get<std::vector<std::string>>();
            module.apiSurfaces =
                row.at("apiSurfaces").get<std::vector<std::string>>();
            module.blocksSurfaces =
                row.at("blocksSurfaces").get<std::vector<std::string>>();
            module.capabilities =
                row.at("capabilities").get<std::vector<std::string>>();
            module.license = row.at("license").get<std::string>();
            module.trust = row.at("trust").get<std::string>();
            module.origin = row.at("origin").get<std::string>();
            module.offline = row.at("offline").get<bool>();
            module.localSourceHash = row.value("localSourceHash", std::string{});
            module.level = row.value("level", std::string{});
            module.codeNamespace = row.value("namespace", std::string{});
            module.displayName = row.value("displayName", std::string{});
            module.description = row.value("description", std::string{});
            module.example = row.value("example", std::string{});
            module.commands = row.value("commands", -1);
            module.dependsOn = row.value("dependsOn", std::vector<std::string>{});
            module.requiredBy = row.value("requiredBy", std::vector<std::string>{});
            SortUnique(module.dependsOn);
            SortUnique(module.requiredBy);
            module.previewBlockApiIds = row.value("previewBlockApiIds",
                std::vector<std::string>{});
            SortUnique(module.previewBlockApiIds);
            SortUnique(module.artifactKinds);
            SortUnique(module.apiSurfaces);
            SortUnique(module.blocksSurfaces);
            SortUnique(module.capabilities);
            if (!module.localSourceHash.empty() && !module.IsLocal())
                throw std::runtime_error("A project package must be a data library or a code package.");
            candidate.push_back(std::move(module));
        }
        std::sort(candidate.begin(), candidate.end(),
            [](const auto& left, const auto& right)
            {
                return std::tie(left.packageId, left.module) <
                    std::tie(right.packageId, right.module);
            });
        for (std::size_t i = 1; i < candidate.size(); ++i)
        {
            const auto& previous = candidate[i - 1];
            const auto& current = candidate[i];
            if (previous.packageId == current.packageId &&
                (previous.version != current.version || previous.module == current.module ||
                 previous.localSourceHash != current.localSourceHash || previous.trust != current.trust))
                throw std::runtime_error(
                    "Package selection requires one version and unique module IDs.");
        }
        localWarnings_.clear();
        if (value.contains("diagnostics") && value.at("diagnostics").is_array())
            for (const auto& item : value.at("diagnostics"))
                if (item.is_object() && item.value("code", std::string{}) == "Package.Inspect.LocalSkipped")
                    localWarnings_.push_back(item.value("path", std::string{}) + " - " +
                        item.value("message", std::string{}));
        modules_ = std::move(candidate);
        graphHash_ = value.at("graphHash").get<std::string>();
        generationId_ = value.at("generationId").get<std::string>();
        diagnostic.clear();
        return true;
    }
    catch (const std::exception& exception)
    {
        Invalidate();
        diagnostic = exception.what();
        return false;
    }
}

const PackageCatalogModule* PackageStateCatalog::Find(
    std::string_view packageId, std::string_view module) const noexcept
{
    // LoadInspection orders rows by the same key. Rechecking several
    // pinned modules should not scan the entire gallery for each one.
    const auto key = std::tie(packageId, module);
    const auto found = std::lower_bound(modules_.begin(), modules_.end(), key,
        [](const auto& entry, const auto& target)
        {
            return entry.packageId < std::get<0>(target) ||
                (entry.packageId == std::get<0>(target) && entry.module < std::get<1>(target));
        });
    return found != modules_.end() && found->packageId == packageId &&
        found->module == module ? &*found : nullptr;
}

void PackageStateCatalog::Invalidate()
{
    modules_.clear();
    localWarnings_.clear();
    graphHash_.clear();
    generationId_.clear();
}

void PackageTransactionReview::Normalize()
{
    SortUnique(moduleChanges);
    SortUnique(surfaceChanges);
    SortUnique(artifactChanges);
    SortUnique(capabilities);
    SortUnique(usageImpact);
    SortUnique(refreshPlan);
}

void ProjectReadinessSession::SetRecoveryRequired(bool value) noexcept
{ recoveryRequired_ = value; }
void ProjectReadinessSession::SetInvalid(bool value) noexcept
{ invalid_ = value; }
void ProjectReadinessSession::SetMutating(bool value) noexcept
{ mutating_ = value; }
void ProjectReadinessSession::SetDirty(bool value) noexcept
{ dirty_ = value; }
void ProjectReadinessSession::SetToolingOutOfDate(bool value) noexcept
{ toolingOutOfDate_ = value; }
void ProjectReadinessSession::SetArtifactsOutOfDate(bool value) noexcept
{ artifactsOutOfDate_ = value; }
void ProjectReadinessSession::SetConformanceFailed(bool value) noexcept
{ conformanceFailed_ = value; }

ProjectReadinessState ProjectReadinessSession::State() const noexcept
{
    if (recoveryRequired_) return ProjectReadinessState::RecoveryRequired;
    if (invalid_) return ProjectReadinessState::Invalid;
    if (mutating_) return ProjectReadinessState::Mutating;
    if (dirty_) return ProjectReadinessState::Dirty;
    if (toolingOutOfDate_) return ProjectReadinessState::ToolingOutOfDate;
    if (artifactsOutOfDate_) return ProjectReadinessState::ArtifactsOutOfDate;
    if (conformanceFailed_) return ProjectReadinessState::ConformanceFailed;
    return ProjectReadinessState::Ready;
}

struct PackageModuleWorkflow::ActiveReview final
{
    PackageWorkflowCapture base;
    PackageTransactionReview review;
    std::string candidateManifest;
    std::string candidateLock;
    // Includes pinned data even when the operation targets a built-in.
    std::vector<PackageCatalogModule> localInputs;
    std::filesystem::path stagingRoot;
    ProjectMutationLease lease;
    PackageHistoryIntent historyIntent = PackageHistoryIntent::Forward;
    bool applyAttempted = false;
};

PackageModuleWorkflow::PackageModuleWorkflow(
    ProjectReadinessSession& readiness, PackageStateCatalog& catalog)
    : readiness_(readiness), catalog_(catalog)
{
}

PackageModuleWorkflow::~PackageModuleWorkflow()
{
    ReleaseActive(true);
}

PackageWorkflowResult PackageModuleWorkflow::Prepare(
    const PackageWorkflowPrepareRequest& request)
{
    if (active_)
        return {PackageWorkflowStatus::Rejected,
            "Project.PackageTransaction.Reentrant",
            "A package review is already active.", {}};
    if (request.relevantBuffersDirty)
        return {PackageWorkflowStatus::Rejected,
            "Project.PackageTransaction.SaveAllRequired",
            "Relevant project, source, scene, input, or UI buffers must be saved first.", {}};
    if (!request.recapture || !request.resolveCandidate ||
        request.capture.projectRoot.empty() ||
        request.capture.manifestPath.empty() || request.capture.lockPath.empty())
        return {PackageWorkflowStatus::Rejected,
            "Project.PackageTransaction.InvalidRequest",
            "Capture, recapture, paths, and resolver are required.", {}};

    const auto* selected = catalog_.Find(request.packageId, request.module);
    if (selected && (!request.capture.derivedStateCurrent ||
        catalog_.GraphHash().empty() || catalog_.GenerationId().empty() ||
        catalog_.GraphHash() != request.capture.graphHash ||
        catalog_.GenerationId() != request.capture.generationId ||
        !selected->CanChange()))
        return {PackageWorkflowStatus::Rejected,
            "Project.PackageTransaction.StaleCatalog",
            "Refresh the offline catalog before changing this module.", {}};
    if (!selected && !catalog_.Modules().empty())
        return {PackageWorkflowStatus::Rejected,
            "Project.PackageTransaction.ModuleNotFound",
            "The requested module is absent from the current catalog.", {}};
    if (selected && request.operation == PackageModuleOperation::Disable &&
        std::find(selected->artifactKinds.begin(), selected->artifactKinds.end(),
            "managedReference") != selected->artifactKinds.end())
        return {PackageWorkflowStatus::Rejected,
            "Project.PackageTransaction.RequiredReference",
            "This module supplies the project's managed runtime reference.", {}};
    const std::string version = selected ? selected->version : std::string{};
    const bool local = selected && selected->IsLocal();
    const bool code = selected && selected->IsLocalCode();
    const auto edit = DependencyIntentEditor::Edit(request.capture.manifestBytes,
        request.packageId, request.module, request.operation, version,
        local ? std::string_view(selected->origin) : std::string_view{},
        code ? selected->capabilities : std::vector<std::string>{});
    if (edit.status == DependencyIntentEditStatus::NoChanges)
        return {PackageWorkflowStatus::NoChanges, {}, {}, {}};
    if (edit.status != DependencyIntentEditStatus::Changed)
        return {PackageWorkflowStatus::Rejected, edit.code, edit.message, {}};

    auto [lease, acquired] = ProjectMutationLease::Acquire(
        request.capture.projectRoot, "package-module");
    if (!acquired.succeeded)
        return {PackageWorkflowStatus::Rejected, acquired.code, acquired.message, {}};
    readiness_.SetMutating(true);
    auto active = std::make_unique<ActiveReview>();
    active->base = request.capture;
    for (const auto& input : catalog_.Modules())
        if ((input.trust == "ProjectLocalData" || input.trust == "ProjectLocalCode") &&
            (input.enabled || &input == selected))
            active->localInputs.push_back(input);
    active->candidateManifest = edit.candidateBytes;
    active->historyIntent = request.historyIntent;
    active->lease = std::move(lease);
    active->review.transactionId = TransactionId();
    active->stagingRoot = active->lease.ProjectRoot() /
        ".saga/local/transactions/package" / active->review.transactionId;
    std::error_code error;
    std::filesystem::create_directories(active->stagingRoot, error);
    const auto stagedManifest = active->stagingRoot / "candidate.sagaproj";
    if (!error)
    {
        std::ofstream output(stagedManifest, std::ios::binary | std::ios::trunc);
        output.write(active->candidateManifest.data(),
            static_cast<std::streamsize>(active->candidateManifest.size()));
        output.flush();
        if (!output) error = std::make_error_code(std::errc::io_error);
    }
    if (error)
    {
        std::filesystem::remove_all(active->stagingRoot, error);
        readiness_.SetMutating(false);
        return {PackageWorkflowStatus::Rejected,
            "Project.PackageTransaction.StagingFailed", SagaEngine::Core::ErrorText(error), {}};
    }

    const auto resolved = request.resolveCandidate(stagedManifest,
        active->stagingRoot);
    if (!resolved.passed)
    {
        std::filesystem::remove_all(active->stagingRoot, error);
        readiness_.SetMutating(false);
        return {PackageWorkflowStatus::Rejected,
            resolved.code.empty() ? "Project.PackageTransaction.ResolverFailed" : resolved.code,
            resolved.message, {}};
    }
    if (resolved.candidateLockBytes.empty() ||
        resolved.candidateGraphHash.empty() || resolved.inspectionBytes.empty())
    {
        std::filesystem::remove_all(active->stagingRoot, error);
        readiness_.SetMutating(false);
        return {PackageWorkflowStatus::Rejected,
            "Project.PackageTransaction.InvalidCandidate",
            "Resolver output requires a lock, graph identity, and inspection catalog.", {}};
    }
    if (!SameCapture(request.capture, request.recapture()))
    {
        std::filesystem::remove_all(active->stagingRoot, error);
        readiness_.SetMutating(false);
        return {PackageWorkflowStatus::Rejected,
            "Project.PackageTransaction.StaleReview",
            "Canonical inputs changed while the candidate was resolving.", {}};
    }
    active->candidateLock = resolved.candidateLockBytes;
    active->review.operation = request.operation;
    active->review.packageId = request.packageId;
    active->review.module = request.module;
    active->review.baseIntentHash = Sha256(request.capture.manifestBytes);
    active->review.candidateIntentHash = Sha256(active->candidateManifest);
    active->review.baseGraphHash = request.capture.graphHash;
    active->review.candidateGraphHash = resolved.candidateGraphHash;
    active->review.moduleChanges = {
        std::string(request.operation == PackageModuleOperation::Enable ? "+" : "-") +
        request.packageId + "/" + request.module};
    active->review.refreshPlan = {"Generation refresh", "Script analysis",
        "Package and Blocks catalog refresh"};

    PackageStateCatalog candidateCatalog;
    std::string catalogDiagnostic;
    if (!candidateCatalog.LoadInspection(resolved.inspectionBytes,
        catalogDiagnostic))
    {
        std::filesystem::remove_all(active->stagingRoot, error);
        readiness_.SetMutating(false);
        return {PackageWorkflowStatus::Rejected,
            "Project.PackageTransaction.InvalidCandidateCatalog",
            catalogDiagnostic, {}};
    }
    const auto* row = candidateCatalog.Find(request.packageId, request.module);
    if (candidateCatalog.GraphHash() != resolved.candidateGraphHash || !row ||
        !row->CanChange() || row->IsLocal() != local || row->IsLocalCode() != code ||
        !MatchLocalInputs(active->localInputs, candidateCatalog) ||
        (!version.empty() && row->version != version) ||
        row->enabled != (request.operation == PackageModuleOperation::Enable))
    {
        std::filesystem::remove_all(active->stagingRoot, error);
        readiness_.SetMutating(false);
        return {PackageWorkflowStatus::Rejected,
            "Project.PackageTransaction.CandidateMismatch",
            "The resolved graph does not match the requested module change.", {}};
    }
    active->review.version = row->version;
    active->review.localSourceHash = row->localSourceHash;
    active->review.capabilities = row->capabilities;
    active->review.license = row->license;
    active->review.trust = row->trust;
    active->review.offline = row->offline;
    active->review.surfaceChanges = row->apiSurfaces;
    active->review.surfaceChanges.insert(active->review.surfaceChanges.end(),
        row->blocksSurfaces.begin(), row->blocksSurfaces.end());
    active->review.artifactChanges = row->artifactKinds;
    if (request.operation == PackageModuleOperation::Disable)
    {
        if (!request.analyzeUsage)
        {
            std::filesystem::remove_all(active->stagingRoot, error);
            readiness_.SetMutating(false);
            return {PackageWorkflowStatus::Rejected,
                "Project.PackageTransaction.UsageAnalysisRequired",
                "Disable requires a fresh module usage analysis.", {}};
        }
        const auto usage = request.analyzeUsage(
            request.packageId, request.module, active->stagingRoot);
        // A failed analysis carries no inputs to compare: its own reason is
        // the one the person needs.
        const bool stale = usage.passed && (usage.sourceInventoryHash != request.capture.sourceInventoryHash ||
            usage.generationId != request.capture.generationId ||
            usage.generationHash != request.capture.generationHash ||
            usage.graphHash != request.capture.graphHash ||
            usage.ownershipCatalogHash != request.capture.ownershipCatalogHash ||
            (!usage.projectHash.empty() &&
                usage.projectHash != request.capture.projectHash) ||
            (!usage.lockHash.empty() && usage.lockHash != request.capture.lockHash) ||
            (!usage.generationManifestHash.empty() &&
                usage.generationManifestHash !=
                    request.capture.generationManifestHash) ||
            (!usage.referenceInventoryHash.empty() &&
                usage.referenceInventoryHash !=
                    request.capture.referenceInventoryHash));
        if (!usage.passed || stale)
        {
            std::filesystem::remove_all(active->stagingRoot, error);
            readiness_.SetMutating(false);
            return {PackageWorkflowStatus::Rejected,
                stale ? "Project.PackageTransaction.StaleUsageAnalysis" : usage.code,
                stale ? "Module usage inputs changed." : usage.message, {}};
        }
        active->review.usageImpact = usage.usages;
        active->review.usageLocations = usage.locations;
        for (const auto& location : usage.locations)
        {
            active->review.usageImpact.push_back(
                location.sourcePath.generic_string() + ":" +
                std::to_string(location.startLine) + ":" +
                std::to_string(location.startColumn) + " " +
                location.documentationId);
        }
        if (!usage.usages.empty() || !usage.locations.empty())
        {
            active->review.blocked = true;
            const auto blockedReview = active->review;
            std::filesystem::remove_all(active->stagingRoot, error);
            readiness_.SetMutating(false);
            return {PackageWorkflowStatus::Rejected,
                "Project.PackageTransaction.ModuleInUse",
                "The module has semantic usages in saved source.", blockedReview};
        }
        if (!SameCapture(request.capture, request.recapture()))
        {
            std::filesystem::remove_all(active->stagingRoot, error);
            readiness_.SetMutating(false);
            return {PackageWorkflowStatus::Rejected,
                "Project.PackageTransaction.StaleUsageAnalysis",
                "Canonical inputs changed during module usage analysis.", {}};
        }
    }
    active->review.Normalize();
    const auto review = active->review;
    active_ = std::move(active);
    return {PackageWorkflowStatus::Prepared, {}, {}, review};
}

PackageWorkflowResult PackageModuleWorkflow::Apply(
    std::string_view transactionId,
    const std::function<PackageWorkflowCapture()>& recapture,
    const std::function<PackageRefreshResult()>& refresh,
    const std::function<PackageRefreshResult(const PackageWorkflowCapture&)>& inspectCurrent)
{
    if (!active_ && transactionId == lastAppliedTransactionId_)
        return {PackageWorkflowStatus::Rejected,
            "Project.PackageTransaction.AlreadyApplied",
            "A reviewed transaction can be applied only once.", {}};
    if (!active_ || active_->review.transactionId != transactionId)
        return {PackageWorkflowStatus::Rejected,
            "Project.PackageTransaction.UnknownReview",
            "Apply accepts exactly the active reviewed transaction.", {}};
    if (active_->applyAttempted)
        return {PackageWorkflowStatus::Rejected,
            "Project.PackageTransaction.AlreadyApplied",
            "A reviewed transaction can be applied only once.", active_->review};
    active_->applyAttempted = true;
    if (!active_->localInputs.empty())
    {
        // Reuse the managed parser and the canonical project root. Never read
        // a path supplied by the panel, and never repin data during Apply.
        const auto inspected = inspectCurrent ? inspectCurrent(active_->base) : PackageRefreshResult{};
        PackageStateCatalog fresh;
        std::string diagnostic;
        if (!inspected.passed || !fresh.LoadInspection(inspected.inspectionBytes, diagnostic) ||
            fresh.GraphHash() != active_->base.graphHash ||
            fresh.GenerationId() != active_->base.generationId ||
            !MatchLocalInputs(active_->localInputs, fresh))
        {
            auto review = active_->review;
            review.stale = true;
            ReleaseActive(true);
            readiness_.SetMutating(false);
            return {PackageWorkflowStatus::Rejected,
                "Project.PackageTransaction.LocalSourceChanged",
                "Local data changed or could not be verified. Refresh and review again.", review};
        }
    }
    const auto current = recapture ? recapture() : PackageWorkflowCapture{};
    if (current.manifestBytes != active_->base.manifestBytes ||
        current.lockBytes != active_->base.lockBytes)
    {
        const auto review = active_->review;
        ReleaseActive(true);
        readiness_.SetMutating(false);
        return {PackageWorkflowStatus::Rejected,
            "Project.PackageTransaction.ExternalConflict",
            "Canonical package inputs changed after review.", review};
    }
    if (current.sourceInventoryHash != active_->base.sourceInventoryHash)
    {
        const auto review = active_->review;
        ReleaseActive(true);
        readiness_.SetMutating(false);
        return {PackageWorkflowStatus::Rejected,
            "Project.PackageTransaction.StaleUsageAnalysis",
            "Saved source inventory changed after review.", review};
    }
    if (current.generationId != active_->base.generationId ||
        current.generationHash != active_->base.generationHash ||
        current.graphHash != active_->base.graphHash ||
        current.ownershipCatalogHash != active_->base.ownershipCatalogHash)
    {
        const auto review = active_->review;
        ReleaseActive(true);
        readiness_.SetMutating(false);
        return {PackageWorkflowStatus::Rejected,
            "Project.PackageTransaction.StaleReview",
            "Package generation or ownership identity changed after review.", review};
    }

    const auto manifestRelative = std::filesystem::relative(
        active_->base.manifestPath, active_->lease.ProjectRoot());
    const auto lockRelative = std::filesystem::relative(
        active_->base.lockPath, active_->lease.ProjectRoot());
    ProjectMutationTransaction transaction(active_->lease,
        active_->review.transactionId, "package-workflow-v1");
    auto mutation = transaction.Stage({
        {manifestRelative, active_->candidateManifest},
        {lockRelative, active_->candidateLock}});
    if (mutation.succeeded) mutation = transaction.MarkCommit();
    if (mutation.succeeded) mutation = transaction.Publish();
    if (!mutation.succeeded)
    {
        const auto review = active_->review;
        if (transaction.Journal().commitMarker)
        {
            readiness_.SetRecoveryRequired(true);
            ReleaseActive(false);
        }
        else
        {
            readiness_.SetMutating(false);
            ReleaseActive(true);
        }
        return {PackageWorkflowStatus::Rejected, mutation.code,
            mutation.message, review};
    }

    switch (active_->historyIntent)
    {
    case PackageHistoryIntent::Forward:
        if (historyCursor_ < history_.size()) history_.resize(historyCursor_);
        history_.push_back(active_->review);
        historyCursor_ = history_.size();
        break;
    case PackageHistoryIntent::Undo:
        if (historyCursor_ > 0) --historyCursor_;
        break;
    case PackageHistoryIntent::Redo:
        if (historyCursor_ < history_.size()) ++historyCursor_;
        break;
    }
    lastAppliedTransactionId_ = active_->review.transactionId;
    refreshPending_ = true;
    ReleaseActive(true);
    return FinishRefresh(refresh ? refresh() : PackageRefreshResult{},
        PackageWorkflowStatus::Applied);
}

PackageWorkflowResult PackageModuleWorkflow::Cancel()
{
    if (!active_)
        return {PackageWorkflowStatus::Rejected,
            "Project.PackageTransaction.NoActiveReview",
            "There is no review to cancel.", {}};
    ReleaseActive(true);
    readiness_.SetMutating(false);
    return {PackageWorkflowStatus::Cancelled, {}, {}, {}};
}

PackageWorkflowResult PackageModuleWorkflow::RetryRefresh(
    const std::function<PackageRefreshResult()>& refresh)
{
    if (!refreshPending_)
        return {PackageWorkflowStatus::Rejected,
            "Project.PackageTransaction.NoRefreshPending",
            "No committed package input requires refresh.", {}};
    return FinishRefresh(refresh ? refresh() : PackageRefreshResult{},
        PackageWorkflowStatus::Applied);
}

PackageWorkflowResult PackageModuleWorkflow::FinishRefresh(
    const PackageRefreshResult& refresh, PackageWorkflowStatus success)
{
    readiness_.SetMutating(false);
    if (!refresh.passed)
    {
        refreshPending_ = true;
        readiness_.SetToolingOutOfDate(true);
        catalog_.Invalidate();
        return {PackageWorkflowStatus::ToolingOutOfDate,
            refresh.code.empty() ? "Project.PackageTransaction.RefreshFailed" : refresh.code,
            refresh.message, {}};
    }
    std::string diagnostic;
    if (!catalog_.LoadInspection(refresh.inspectionBytes, diagnostic))
    {
        refreshPending_ = true;
        readiness_.SetToolingOutOfDate(true);
        return {PackageWorkflowStatus::ToolingOutOfDate,
            "Project.PackageTransaction.RefreshCatalogInvalid", diagnostic, {}};
    }
    refreshPending_ = false;
    readiness_.SetToolingOutOfDate(false);
    return {success, {}, {}, {}};
}

void PackageModuleWorkflow::ReleaseActive(bool removeStaging)
{
    if (!active_) return;
    if (removeStaging)
    {
        std::error_code error;
        std::filesystem::remove_all(active_->stagingRoot, error);
    }
    active_.reset();
}

bool PackageModuleWorkflow::Active() const noexcept { return active_ != nullptr; }
const std::vector<PackageTransactionReview>& PackageModuleWorkflow::History() const noexcept
{ return history_; }

std::optional<PackageTransactionReview> PackageModuleWorkflow::UndoIntent() const
{
    if (historyCursor_ == 0) return std::nullopt;
    auto review = history_[historyCursor_ - 1];
    review.transactionId.clear();
    review.operation = review.operation == PackageModuleOperation::Enable
        ? PackageModuleOperation::Disable : PackageModuleOperation::Enable;
    return review;
}

std::optional<PackageTransactionReview> PackageModuleWorkflow::RedoIntent() const
{
    if (historyCursor_ >= history_.size()) return std::nullopt;
    auto review = history_[historyCursor_];
    review.transactionId.clear();
    return review;
}
}
