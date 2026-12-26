// SPDX-License-Identifier: MPL-2.0

#pragma once
#include "SagaEditor/Project/SagaProjectKitClient.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>
namespace SagaEditor {
struct ProjectInfo {
    std::string projectId;
    std::string name;
    std::string rootPath;
    std::string manifestPath;
    std::string engineVersion;
    std::uint32_t schemaVersion = 0;
    std::vector<ValidatedProjectDescriptor::SourceReference> sources;
};
class ProjectManager {
public:
    explicit ProjectManager(std::shared_ptr<IProjectToolClient> client = {});
    ~ProjectManager();
    [[nodiscard]] ProjectToolResult CreateStarterArena(
        const ProjectTemplateRequest& request);
    [[nodiscard]] ProjectToolResult CreateProject(
        const ProjectTemplateRequest& request);
    bool          OpenProject(const std::string& path);
    void          CloseProject();
    bool          IsProjectOpen() const noexcept;
    const ProjectInfo& GetCurrentProject() const;
    /// Why the last OpenProject call failed; empty after a successful open.
    [[nodiscard]] const std::vector<DocumentDiagnostic>& LastDiagnostics() const noexcept;
    void SetOnProjectChanged(std::function<void()> cb);
private:
    friend class EditorDocumentWorkspace;
    void RecordAssetSource(const std::string& id, const std::filesystem::path& relative);
    /// Takes back RecordAssetSource for an asset the project no longer lists.
    void ForgetAssetSource(const std::string& id);
    struct Impl; std::unique_ptr<Impl> m_impl;
};
} // namespace SagaEditor
