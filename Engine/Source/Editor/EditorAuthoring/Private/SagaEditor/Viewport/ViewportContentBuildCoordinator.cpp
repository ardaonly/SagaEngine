// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Viewport/ViewportContentBuildCoordinator.h"

#include "SagaEditor/Documents/Document.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <utility>
#include <vector>

namespace SagaEditor
{
namespace
{
std::string HashFile(const std::filesystem::path& path)
{
    std::error_code error;
    const auto bytes = ReadDocumentBytes(path, error);
    return error ? std::string{} : HashDocumentBytes(bytes);
}

bool Cancelled(const std::atomic_bool* flag)
{
    return flag && flag->load(std::memory_order_acquire);
}

std::optional<std::string> HashTree(const std::filesystem::path& path,
                                    const std::atomic_bool* cancellation)
{
    std::error_code error;
    std::vector<std::filesystem::path> files;
    // An optional source directory may not exist yet.
    if (!std::filesystem::exists(path, error))
    {
        if (error) return {};
        return std::string{};
    }
    if (std::filesystem::is_regular_file(path, error)) files.push_back(path);
    else if (!error && std::filesystem::is_directory(path, error))
    {
        std::filesystem::recursive_directory_iterator it(path, error), end;
        for (; !error && it != end; it.increment(error))
        {
            if (Cancelled(cancellation)) return {};
            if (it->is_regular_file(error)) files.push_back(it->path());
            if (error) return {};
        }
    }
    if (error || Cancelled(cancellation)) return {};
    std::sort(files.begin(), files.end());
    std::string material;
    for (const auto& file : files)
    {
        if (Cancelled(cancellation)) return {};
        const auto hash = HashFile(file);
        if (hash.empty()) return {};
        material += std::filesystem::relative(file, path.parent_path(), error).generic_string();
        material += ':';
        material += hash;
        material += '\n';
        if (error) return {};
    }
    return HashDocumentBytes(material);
}

bool SameContentIdentity(const ViewportContentBuildRequest& left,
                         const ViewportContentBuildRequest& right)
{
    if (left.operationId == right.operationId) return left == right;
    auto normalizedLeft = left;
    auto normalizedRight = right;
    normalizedLeft.operationId.clear();
    normalizedRight.operationId.clear();
    return normalizedLeft == normalizedRight;
}
}

std::optional<ViewportContentBuildRequest> ViewportContentBuildCoordinator::Request(
    ViewportContentBuildRequest request)
{
    cancelled_ = false;
    if (active_)
    {
        pending_ = std::move(request);
        return std::nullopt;
    }
    active_ = std::move(request);
    return active_;
}

ViewportContentBuildCompletion ViewportContentBuildCoordinator::Complete(
    ViewportContentBuildResult result,
    const std::optional<ViewportContentBuildRequest>& currentWorkspaceIdentity)
{
    ViewportContentBuildCompletion completion;
    if (!active_ || result.request != *active_)
    {
        completion.stale = true;
        completion.diagnosticCode = "EditorRender.ContentBuild.UnknownCompletion";
        completion.diagnosticMessage = "A viewport build completed outside the active operation.";
        return completion;
    }

    const bool current = !result.inputsChanged && currentWorkspaceIdentity &&
        SameContentIdentity(result.request, *currentWorkspaceIdentity);
    const bool newest = !pending_;
    if (cancelled_ || result.cancelled)
    {
        completion.diagnosticCode = "EditorRender.ContentBuild.Cancelled";
        completion.diagnosticMessage = "Viewport content build was cancelled.";
    }
    else if (!current || !newest)
    {
        completion.stale = true;
        completion.diagnosticCode = "EditorRender.ContentBuild.StaleResult";
        completion.diagnosticMessage =
            "Viewport content changed while this immutable build request was active.";
    }
    else if (!result.passed)
    {
        completion.diagnosticCode = result.diagnosticCode.empty()
            ? "EditorRender.ContentBuild.Failed" : result.diagnosticCode;
        completion.diagnosticMessage = std::move(result.diagnosticMessage);
    }
    else
    {
        publishedRoot_ = result.contentRoot;
        completion.publish = true;
        completion.contentRoot = publishedRoot_;
    }

    active_.reset();
    cancelled_ = false;
    if (pending_)
    {
        active_ = std::move(pending_);
        pending_.reset();
        completion.nextRequest = active_;
    }
    return completion;
}

void ViewportContentBuildCoordinator::Cancel() noexcept
{
    cancelled_ = true;
    pending_.reset();
}

std::optional<ViewportContentBuildRequest> CaptureViewportContentInputs(
    const EditorDocumentWorkspace& workspace, std::string operationId)
{
    const auto* project = workspace.Project();
    const auto* projectSource = workspace.ProjectSource();
    const auto* scene = workspace.ActiveScene();
    if (!project || !projectSource || !scene) return std::nullopt;

    ViewportContentBuildRequest request;
    request.operationId = std::move(operationId);
    request.workspaceGeneration = workspace.Generation();
    request.requestedAtRevision = workspace.RevisionFence()->load(std::memory_order_acquire);
    request.projectIdentity = project->projectId;
    request.projectRoot = project->rootPath;
    request.projectManifestPath = project->manifestPath;
    request.sceneSourcePath = scene->Snapshot().canonicalSourcePath;
    request.sceneSourceIdentity = scene->SceneId() + ":" +
        scene->Snapshot().canonicalSourcePath.generic_string();
    request.sceneSourceHash = HashDocumentBytes(scene->Snapshot().baseDiskHash + ":" +
        std::to_string(scene->Snapshot().inMemoryRevision));

    for (const auto& source : project->sources)
    {
        if (source.category == "scene" || source.category == "scriptFolder" ||
            source.category == "inputMap") continue;
        request.assetSources.push_back({source.id + ":" + source.relativePath.generic_string(),
                                        source.absolutePath});
    }
    return request;
}

std::optional<ViewportContentBuildRequest> ResolveViewportContentInputs(
    ViewportContentBuildRequest request, const std::atomic_bool* cancellation)
{
    if (Cancelled(cancellation)) return {};
    request.projectManifestHash = HashFile(request.projectManifestPath);
    if (request.projectManifestHash.empty() || Cancelled(cancellation)) return {};
    if (!request.sceneSourcePath.empty())
    {
        std::error_code error;
        const bool exists = std::filesystem::exists(request.sceneSourcePath, error);
        if (error) return {};
        request.sceneDiskHash = exists ? HashFile(request.sceneSourcePath) : std::string{};
        if (exists && request.sceneDiskHash.empty()) return {};
    }
    std::string assetMaterial;
    for (const auto& source : request.assetSources)
    {
        if (Cancelled(cancellation)) return {};
        const auto tree = HashTree(source.path, cancellation);
        if (!tree) return {};
        assetMaterial += source.identity + ":" + *tree + "\n";
    }
    request.assetSourceHash = HashDocumentBytes(assetMaterial);

    const auto packageCurrent = request.projectRoot / "Build/Packages/current.json";
    try
    {
        std::ifstream input(packageCurrent, std::ios::binary);
        const auto json = nlohmann::json::parse(input);
        request.packageGenerationIdentity = json.value("generationId", std::string{});
        request.packageGenerationHash = json.value("generationHash", std::string{});
    }
    catch (const nlohmann::json::exception&)
    {
        request.packageGenerationIdentity.clear();
        request.packageGenerationHash.clear();
    }
    if (Cancelled(cancellation) || request.sceneSourceHash.empty() ||
        request.assetSourceHash.empty()) return std::nullopt;
    return request;
}

bool CanReuseViewportContent(const ViewportContentBuildRequest& published,
                             const ViewportContentBuildRequest& candidate)
{
    return !published.projectManifestHash.empty() && !published.assetSourceHash.empty() &&
        !published.sceneDiskHash.empty() &&
        published.workspaceGeneration == candidate.workspaceGeneration &&
        published.projectIdentity == candidate.projectIdentity &&
        published.projectRoot == candidate.projectRoot &&
        published.projectManifestPath == candidate.projectManifestPath &&
        published.projectManifestHash == candidate.projectManifestHash &&
        published.sceneSourceIdentity == candidate.sceneSourceIdentity &&
        published.sceneSourcePath == candidate.sceneSourcePath &&
        published.sceneDiskHash == candidate.sceneDiskHash &&
        published.assetSources == candidate.assetSources &&
        published.assetSourceHash == candidate.assetSourceHash &&
        published.packageGenerationIdentity == candidate.packageGenerationIdentity &&
        published.packageGenerationHash == candidate.packageGenerationHash;
}

std::optional<ViewportContentBuildRequest> CaptureViewportContentBuildRequest(
    const EditorDocumentWorkspace& workspace, std::string operationId)
{
    auto inputs = CaptureViewportContentInputs(workspace, std::move(operationId));
    if (!inputs) return {};
    return ResolveViewportContentInputs(std::move(*inputs));
}

} // namespace SagaEditor
