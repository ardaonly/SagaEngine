// SPDX-License-Identifier: MPL-2.0

#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace SagaEditor
{

class EditorDocumentWorkspace;

struct ViewportAssetSource final
{
    std::string identity;
    std::filesystem::path path;
    bool operator==(const ViewportAssetSource&) const = default;
};

struct ViewportContentBuildRequest final
{
    std::string operationId;
    std::uint64_t workspaceGeneration = 0;
    std::string projectIdentity;
    std::filesystem::path projectRoot;
    std::filesystem::path projectManifestPath;
    std::string projectManifestHash;
    std::string sceneSourceIdentity;
    std::string sceneSourceHash;
    std::string assetSourceHash;
    std::string packageGenerationIdentity;
    std::string packageGenerationHash;
    std::uint64_t requestedAtRevision = 0;
    std::filesystem::path sceneSourcePath{};
    std::string sceneDiskHash{};
    std::vector<ViewportAssetSource> assetSources{};

    bool operator==(const ViewportContentBuildRequest&) const = default;
};

struct ViewportContentBuildResult final
{
    ViewportContentBuildRequest request;
    bool passed = false;
    bool cancelled = false;
    std::filesystem::path contentRoot;
    std::string diagnosticCode;
    std::string diagnosticMessage;
    std::optional<ViewportContentBuildRequest> verifiedInputs{};
    bool inputsChanged = false;
};

struct ViewportContentBuildCompletion final
{
    bool publish = false;
    bool stale = false;
    std::filesystem::path contentRoot;
    std::string diagnosticCode;
    std::string diagnosticMessage;
    std::optional<ViewportContentBuildRequest> nextRequest;
};

/// Qt-free single-flight publication barrier for immutable viewport content.
class ViewportContentBuildCoordinator final
{
public:
    [[nodiscard]] std::optional<ViewportContentBuildRequest> Request(
        ViewportContentBuildRequest request);
    [[nodiscard]] ViewportContentBuildCompletion Complete(
        ViewportContentBuildResult result,
        const std::optional<ViewportContentBuildRequest>& currentWorkspaceIdentity);
    void Cancel() noexcept;

    [[nodiscard]] bool Active() const noexcept { return active_.has_value(); }
    [[nodiscard]] bool Pending() const noexcept { return pending_.has_value(); }
    [[nodiscard]] const std::filesystem::path& PublishedRoot() const noexcept
    { return publishedRoot_; }

private:
    std::optional<ViewportContentBuildRequest> active_;
    std::optional<ViewportContentBuildRequest> pending_;
    std::filesystem::path publishedRoot_;
    bool cancelled_ = false;
};

/// Copy workspace values on its owning thread. No file reads or widget references.
[[nodiscard]] std::optional<ViewportContentBuildRequest>
CaptureViewportContentInputs(const EditorDocumentWorkspace& workspace, std::string operationId);

/// Read the manifest, asset trees and package generation from a worker.
[[nodiscard]] std::optional<ViewportContentBuildRequest>
ResolveViewportContentInputs(ViewportContentBuildRequest request,
                             const std::atomic_bool* cancellation = nullptr);

/// The packager reads disk inputs. Publication still checks the live scene revision.
[[nodiscard]] bool CanReuseViewportContent(const ViewportContentBuildRequest& published,
                                           const ViewportContentBuildRequest& candidate);

[[nodiscard]] std::optional<ViewportContentBuildRequest>
CaptureViewportContentBuildRequest(const EditorDocumentWorkspace& workspace,
                                   std::string operationId);

} // namespace SagaEditor
