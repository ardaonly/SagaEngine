// SPDX-License-Identifier: MPL-2.0
/// @file EditorWorkspaceSession.cpp
/// @brief EditorWorkspaceSession implementation.

#include "SagaEditor/Shell/EditorWorkspaceSession.h"
#include "SagaEditor/Host/EditorHost.h"
#include "SagaEditor/Authoring/AuthoringMode.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"
#include "SagaEditor/Settings/IEditorSettingsStore.h"
#include "SagaEditor/Shell/EditorShell.h"
#include "SagaEditor/UI/IUIMainWindow.h"

#include <utility>

namespace SagaEditor
{

EditorWorkspaceSession::EditorWorkspaceSession() = default;

EditorWorkspaceSession::~EditorWorkspaceSession()
{
    Unmount();
}

EditorWorkspaceSession::EditorWorkspaceSession(EditorWorkspaceSession&&) noexcept = default;

EditorWorkspaceSession& EditorWorkspaceSession::operator=(EditorWorkspaceSession&& other) noexcept
{
    if (this != &other)
    {
        Unmount();
        m_host = std::move(other.m_host);
        m_shell = std::move(other.m_shell);
        m_lastDiagnostics = std::move(other.m_lastDiagnostics);
    }

    return *this;
}

bool EditorWorkspaceSession::Mount(std::unique_ptr<IUIMainWindow> window,
                       std::unique_ptr<IEditorSettingsStore> settingsStore,
                       const EditorWorkspaceSessionConfig& config)
{
    m_lastDiagnostics.clear();
    const auto fail = [this](std::string code, std::string message,
                             std::filesystem::path path = {})
    {
        m_lastDiagnostics.push_back({std::move(code), std::move(message), std::move(path)});
        return false;
    };
    if (IsMounted() || !window || !settingsStore)
        return fail("Editor.Mount.InvalidRequest",
                    "The editor is already open or was started without a window.");

    auto host = std::make_unique<EditorHost>();
    if (!host->Init(std::move(settingsStore), config.workspacePath))
        return fail("Editor.Mount.HostInitFailed",
                    "Editor services could not start for this workspace.",
                    config.workspacePath);

    if (!config.authoringModeId.empty() &&
        !host->GetAuthoringModeService().SetActive(config.authoringModeId))
    {
        host->Shutdown();
        return fail("Editor.Mount.UnknownWorkMode",
                    "Unknown work mode: " + config.authoringModeId);
    }
    if (!config.projectPath.empty() &&
        !host->GetDocumentWorkspace().OpenProject(config.projectPath))
    {
        m_lastDiagnostics = host->GetDocumentWorkspace().LastOpenDiagnostics();
        host->Shutdown();
        if (m_lastDiagnostics.empty())
            return fail("Project.Open.Failed", "The project could not be opened.",
                        config.projectPath);
        return false;
    }

    EditorShellConfig shellConfig;
    shellConfig.windowTitle = config.windowTitle;
    shellConfig.windowWidth = config.windowWidth;
    shellConfig.windowHeight = config.windowHeight;
    shellConfig.maximized = config.maximized;
    shellConfig.workspacePath = config.workspacePath;
    shellConfig.layoutPreset = config.layoutPreset;
    shellConfig.registerDefaultPanels = config.registerDefaultPanels;
    shellConfig.showOnInit = config.showOnMount;
    shellConfig.runtimeExecutable = config.runtimeExecutable;
    shellConfig.returnHome = config.returnHome;
    shellConfig.workspaceChanged = config.workspaceChanged;
    shellConfig.dirtyChanged = config.dirtyChanged;
    shellConfig.projectWorkflowPrompts = config.projectWorkflowPrompts;

    auto shell = std::make_unique<EditorShell>();
    if (!shell->Init(*host, std::move(window), shellConfig))
    {
        host->Shutdown();
        return fail("Editor.Mount.ShellInitFailed",
                    "The editor window could not be built for this project.",
                    config.projectPath);
    }

    m_host = std::move(host);
    m_shell = std::move(shell);
    return true;
}

void EditorWorkspaceSession::Unmount()
{
    if (m_shell)
        m_shell->Shutdown();
    if (m_host)
        m_host->Shutdown();

    m_shell.reset();
    m_host.reset();
}

bool EditorWorkspaceSession::IsMounted() const noexcept
{
    return m_host != nullptr && m_shell != nullptr;
}

EditorHost* EditorWorkspaceSession::GetHost() noexcept
{
    return m_host.get();
}

const EditorHost* EditorWorkspaceSession::GetHost() const noexcept
{
    return m_host.get();
}

EditorShell* EditorWorkspaceSession::GetShell() noexcept
{
    return m_shell.get();
}

const EditorShell* EditorWorkspaceSession::GetShell() const noexcept
{
    return m_shell.get();
}

const std::vector<DocumentDiagnostic>& EditorWorkspaceSession::LastMountDiagnostics() const noexcept
{
    return m_lastDiagnostics;
}

bool EditorWorkspaceSession::CanCloseWorkspace()
{
    return !m_shell || m_shell->CanCloseWorkspace();
}

} // namespace SagaEditor
