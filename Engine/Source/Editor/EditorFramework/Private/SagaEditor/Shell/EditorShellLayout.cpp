// SPDX-License-Identifier: MPL-2.0
/// @file EditorShellLayout.cpp
/// @brief The editor shell: layouts, presentation, the user's workspace and the
///        composition layout.

#include "SagaEditor/Shell/EditorShell.h"
#include "SagaEditor/Shell/EditorShellDetail.h"
#include "SagaEditor/SceneEditing/SceneSelectionIdentity.h"
#include "SagaEditor/Composition/EditorCompositionSession.h"
#include "SagaEditor/Composition/EditorCompositionShellAdapter.h"
#include "SagaEditor/Host/EditorHost.h"
#include "SagaEditor/Commands/CommandDispatcher.h"
#include "SagaEditor/Commands/CommandRegistry.h"
#include "SagaEditor/Commands/ShortcutManager.h"
#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/Diagnostics/IEditorDiagnosticsService.h"
#include "SagaEditor/Extensions/ExtensionHost.h"
#include "SagaEditor/Notifications/EditorNotificationCenter.h"
#include "SagaEditor/Packages/PackageAuthoring.h"
#include "SagaEditor/Packages/PackageWorkflowController.h"
#include "SagaEditor/SceneEditing/SceneDocumentTransaction.h"
#include "SagaEditor/Settings/IEditorSettingsStore.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"
#include "SagaEditor/Workspaces/UserWorkspace.h"
#include "SagaEditor/Preferences/EditorPreferences.h"
#include "SagaEditor/Play/PlayCheck.h"
#include "SagaEditor/Play/PlayProblemReport.h"
#include "SagaEditor/Play/NetworkCost.h"
#include "SagaEditor/Play/RuntimeProcessController.h"
#include "SagaEditor/Standalone/GameExport.h"
#include "SagaEditor/Standalone/GameExportPreflight.h"
#include "SagaEngine/Core/Platform/ProcessPaths.h"
#include "SagaEditor/Standalone/ExportedGame.h"
#include "SagaEditor/UI/IUIMainWindow.h"
#include "SagaEditor/Shell/ShellCommands.h"
#include "SagaEditor/Shell/PlayAvailability.h"
#include "SagaEditor/Shell/StudioLayout.h"
#include "SagaEditor/Panels/IPanel.h"
#include "SagaEditor/Documents/SourceDocuments.h"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <cctype>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

// Default Qt panels (concrete types live in the Qt backend)
#include "SagaEditor/Panels/HierarchyPanel.h"
#include "SagaEditor/Panels/InspectorPanel.h"
#include "SagaEditor/Panels/AssetBrowserPanel.h"
#include "SagaEditor/Panels/KitPanel.h"
#include "SagaEditor/Panels/ProblemsPanel.h"
#include "SagaEditor/Panels/PackagesPanel.h"
#include "SagaEditor/Panels/PerformanceTransitionPanel.h"
#include "SagaEditor/Panels/CodeBoxPanel.h"
#include "SagaEditor/Panels/ConsolePanel.h"
#include "SagaEditor/Panels/GpuTimingsPanel.h"
#include "SagaEditor/Panels/LocalSessionPanel.h"
#include "SagaEditor/Panels/ReplayTimelinePanel.h"
#include "SagaEditor/Scripting/SagaScriptLanguageServiceSession.h"
#include "SagaEditor/Panels/WorldViewportPanel.h"
#include "SagaEditor/SceneEditing/GameplayPieces.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <string>
namespace SagaEditor
{
using namespace EditorShellDetail;

namespace
{

constexpr const char* kCompositionShellDiagnosticSource =
    "editor.composition.shell";
// Bumped when Saga Studio's default placement changes, so every editor
// starts once from it instead of a placement saved for the older one.
constexpr const char* kStudioLayoutVersionKey = "Editor/StudioLayout/version";
constexpr const char* kStudioLayoutVersion = "1";

std::optional<std::vector<std::uint8_t>> DecodeHex(const std::string& text)
{
    if (text.size() % 2 != 0) return std::nullopt;
    std::vector<std::uint8_t> result;
    result.reserve(text.size() / 2);
    for (std::size_t index = 0; index < text.size(); index += 2)
    {
        unsigned int value = 0;
        const auto parsed = std::from_chars(text.data() + index, text.data() + index + 2,
                                            value, 16);
        if (parsed.ec != std::errc{} || parsed.ptr != text.data() + index + 2)
            return std::nullopt;
        result.push_back(static_cast<std::uint8_t>(value));
    }
    return result;
}

/// The View menu: every panel a game maker opens; the engine's console and
/// GPU timings join it once technical details are on.
std::vector<MenuItemDescriptor> ViewMenuItems(bool technicalDetails)
{
    std::vector<MenuItemDescriptor> items{
        { "Objects",         "saga.command.view.hierarchy",     "",             false },
        { "Properties",      "saga.command.view.inspector",     "",             false },
        { "Kit",             "saga.command.view.kit",           "",             false },
        { "Project",         "saga.command.view.project_sources","",            false },
        { "Code Box",        "saga.command.view.code_box",      "",             false },
        { "Problems",        "saga.command.view.problems",      "",             false },
        { "Packages",        "saga.command.view.packages",      "",             false },
        { "Gameplay Performance", "saga.command.view.performance_transition", "", false },
        { "Console",         "saga.command.view.console",       "",             false },
        { "Local Session",   "saga.command.view.local_session", "",             false },
        { "GPU Timings",     "saga.command.view.gpu_timings",   "",             false },
        { "Replay Timeline", "saga.command.view.replay_timeline", "",           false },
        { "", "", "", true },
        { "Preview Sun",     "saga.command.viewport.preview_sun", "",           false },
        { "", "", "", true },
        { "Customize Editor…", "saga.command.editor.customize", "Ctrl+,",       false },
        { "AI Connection…",    "saga.command.editor.agent_link", "",            false },
    };
    std::vector<std::string_view> hidden;
    if (!technicalDetails)
        hidden = {"saga.command.view.console", "saga.command.view.gpu_timings"};
    std::erase_if(items, [&hidden](const MenuItemDescriptor& item)
    { return std::find(hidden.begin(), hidden.end(), item.commandId) != hidden.end(); });
    return items;
}

/// The status bar's first line: how Saga Studio is used.
constexpr const char* kStudioHint =
    "Add parts from the Kit, change them on the right, and choose Blocks under How deep to open a behavior's blocks.";

[[nodiscard]] bool SameDiagnosticIdentity(const EditorDiagnostic& lhs,
                                          const EditorDiagnostic& rhs)
{
    return lhs.severity == rhs.severity &&
           lhs.code == rhs.code &&
           lhs.message == rhs.message &&
           lhs.location.resource == rhs.location.resource &&
           lhs.location.line == rhs.location.line &&
           lhs.location.column == rhs.location.column;
}

} // namespace

void EditorShell::RegisterLayoutCommands()
{
    m_host->GetCommandRegistry().Register({
        "saga.command.workspace.apply", "Apply Current Workspace", "Workspace",
        [this] { ApplyUserWorkspace(true); }});
    m_host->GetCommandRegistry().Register({
        "saga.command.workspace.capture", "Capture Current Workspace", "Workspace",
        [this]
        { (void)m_host->GetUserWorkspaceService().CaptureUserOverlay(
            m_window->SaveState()); }});
    m_host->GetCommandRegistry().Register({
        "saga.command.workspace.save", "Save Current Workspace", "Workspace",
        [this]
        {
            (void)m_host->GetUserWorkspaceService().CaptureUserOverlay(
                m_window->SaveState());
            (void)m_host->GetUserWorkspaceService().SaveCurrent();
        }});
    m_host->GetCommandRegistry().Register({
        "saga.command.workspace.reset_current", "Reset Current Workspace", "Workspace",
        [this]
        {
            (void)m_host->GetUserWorkspaceService().ResetCurrentWorkspace();
            ApplyUserWorkspace(false);
        }});
    m_host->GetCommandRegistry().Register({
        "saga.command.workspace.reset_layout", "Reset Saga Studio Layout", "Workspace",
        [this]
        {
            (void)m_host->GetUserWorkspaceService().ResetLayoutDefaults();
            ApplyUserWorkspace(false);
        }});
}

void EditorShell::SaveLayout()
{
    if (!m_host || !m_window)
        return;
    (void)m_host->GetUserWorkspaceService().CaptureUserOverlay(
        m_window->SaveState());
    (void)m_host->GetUserWorkspaceService().SaveCurrent();
}

void EditorShell::ApplyStudioLayout(bool restoreLayout)
{
    if (auto* kit = dynamic_cast<KitPanel*>(FindPanel("saga.panel.kit")))
    {
        // One click on a part places it by pointing in the scene.
        kit->SetPointPlacer(
                [this](const std::string& name, float footprint, KitPanel::PlaceAtPoint place,
                       std::function<void()> ended)
                {
                    auto* viewport = dynamic_cast<WorldViewportPanel*>(FindPanel("saga.panel.viewport"));
                    if (!viewport) { if (ended) ended(); return; }
                    if (m_window)
                        m_window->SetStatusMessage("Placing " + name +
                                                   ":  Click to place   R Rotate   Alt+click Give to object   Esc Cancel");
                    viewport->BeginPlacing(std::move(place), [this, ended = std::move(ended)]
                    {
                        if (m_window) m_window->SetStatusMessage({});
                        if (ended) ended();
                    }, footprint, [this](const std::string& entityId)
                    {
                        auto* placingKit = dynamic_cast<KitPanel*>(FindPanel("saga.panel.kit"));
                        return placingKit && placingKit->GiveToObject(entityId);
                    });
                },
                [this]
                {
                    if (auto* viewport = dynamic_cast<WorldViewportPanel*>(FindPanel("saga.panel.viewport")))
                        viewport->CancelPlacing();
                });
        // A double-clicked part goes where the scene view looks.
        kit->SetViewCentre([this]() -> std::optional<std::array<float, 3>>
        {
            auto* viewport = dynamic_cast<WorldViewportPanel*>(FindPanel("saga.panel.viewport"));
            return viewport ? viewport->CentrePoint() : std::nullopt;
        });
        // "/" opens the Kit's quick insert over the scene view.
        if (auto* viewport = dynamic_cast<WorldViewportPanel*>(FindPanel("saga.panel.viewport")))
            kit->SetQuickInsertHost(viewport->Widget());
        // In a 2D scene a click on a Tiles card paints with it in the scene.
        kit->SetTilePainter([this](const std::string& tileId, const std::string& name)
        {
            auto* viewport = dynamic_cast<WorldViewportPanel*>(FindPanel("saga.panel.viewport"));
            if (!viewport) return;
            viewport->PaintTiles(tileId, name);
        });
    }
    ApplyUserWorkspace(restoreLayout);
    ApplyPresentation();
    m_window->SetStatusMessage(kStudioHint);
}

void EditorShell::ApplyPresentation()
{
    if (!m_host || !m_window)
        return;
    const EffectivePresentation presentation =
        m_host->GetEditorPreferences().Effective(SagaStudioLayout());
    m_technicalDetails = presentation.technicalDetails;
    for (const auto& panel : m_panels)
        if (auto* inspector = dynamic_cast<InspectorPanel*>(panel.get()))
            inspector->SetDetail(presentation.technicalDetails ? InspectorDetail::Complete
                                                               : InspectorDetail::Standard);
    if (auto* hierarchy = dynamic_cast<HierarchyPanel*>(FindPanel("saga.panel.hierarchy")))
    {
        hierarchy->SetNetworkCostVisibility(ParseNetworkCostVisibility(presentation.networkCost)
            .value_or(NetworkCostVisibility::Expensive));
        // The scene's objects sit under World, Light & Camera and Players.
        hierarchy->SetKindGroups(true);
    }
    if (auto* codeBox = dynamic_cast<CodeBoxPanel*>(FindPanel("saga.panel.code_box")))
    {
        codeBox->SetPresentation(presentation.codeBoxView,
                                 presentation.blockDepth,
                                 presentation.technicalDetails);
        codeBox->SetBlockLook(presentation.blockLook);
        codeBox->SetBlockValuePanel(presentation.blockValuePanel);
    }
    if (auto* problems = dynamic_cast<ProblemsPanel*>(FindPanel("saga.panel.problems")))
        problems->SetTechnicalDetails(presentation.technicalDetails);
    if (auto* packages = dynamic_cast<PackagesPanel*>(FindPanel("saga.panel.packages")))
        packages->SetTechnicalDetails(presentation.technicalDetails);
    if (m_compositionOwnsToolbar)
        return;
    bool menusChanged = false;
    for (MenuDescriptor& menu : m_layout.menus)
    {
        if (menu.title != "View") continue;
        auto items = ViewMenuItems(presentation.technicalDetails);
        const bool same = items.size() == menu.items.size() &&
            std::equal(items.begin(), items.end(), menu.items.begin(),
                [](const MenuItemDescriptor& lhs, const MenuItemDescriptor& rhs)
                { return lhs.commandId == rhs.commandId && lhs.separator == rhs.separator; });
        if (!same) { menu.items = std::move(items); menusChanged = true; }
    }
    std::vector<MenuItemDescriptor> toolbar;
    for (const std::string& command : presentation.toolbarCommands)
        toolbar.push_back({EditorPreferencesService::ToolbarCommandLabel(command),
                           command, "", false});
    toolbar.push_back({"Customize Editor", "saga.command.editor.customize", "", false});
    const auto sameToolbar = [&toolbar](const std::vector<MenuItemDescriptor>& current)
    {
        if (current.size() != toolbar.size()) return false;
        for (std::size_t index = 0; index < current.size(); ++index)
            if (current[index].commandId != toolbar[index].commandId ||
                current[index].separator != toolbar[index].separator)
                return false;
        return true;
    };
    if (sameToolbar(m_layout.mainToolbarItems) && !menusChanged)
        return;
    m_layout.mainToolbarItems = std::move(toolbar);
    m_activeToolbarCommands = presentation.toolbarCommands;
    m_window->ApplyShellLayout(m_layout);
    SyncWorkflowCommandState();
}

void EditorShell::ApplyUserWorkspace(bool restoreLayout)
{
    const auto presentation = m_host->GetUserWorkspaceService().Effective();
    const StudioLayout& studio = SagaStudioLayout();
    std::unordered_set<std::string> visible;
    for (const auto& dock : presentation.docks)
        if (dock.visible) visible.insert(dock.panelId);
    // A placement saved for an older default layout starts once from Saga
    // Studio's current one; named personal layouts are left exactly as saved.
    if (presentation.identity.rfind("layout:", 0) == 0)
    {
        auto& settings = m_host->GetSettingsStore();
        if (settings.GetString(kStudioLayoutVersionKey, {}) != kStudioLayoutVersion)
        {
            restoreLayout = false;
            settings.SetString(kStudioLayoutVersionKey, kStudioLayoutVersion);
            settings.Flush();
        }
    }
    if (!restoreLayout || presentation.machinePlacementState.empty())
        m_window->ApplyStudioLayout(studio.docks);
    if (restoreLayout && !presentation.machinePlacementState.empty())
    {
        const auto decoded = DecodeHex(presentation.machinePlacementState);
        if (!decoded || !m_window->RestoreState(*decoded))
        {
            m_window->ApplyStudioLayout(studio.docks);
            m_window->SetStatusMessage(
                "Workspace placement was unsupported; logical docking was restored.");
        }
    }
    // Restore panel sizes and positions, then apply Saga Studio's visibility settings.
    for (const auto& panel : m_panels)
        m_window->SetPanelVisible(panel->GetPanelId(),
            visible.contains(panel->GetPanelId()));
}

bool EditorShell::BuildCompositionLayout()
{
    const ResolvedEditorCompositionSnapshot* snapshot =
        GetUsableCompositionSnapshot();
    if (snapshot == nullptr)
    {
        return false;
    }

    EditorCompositionShellAdapter adapter;
    EditorCompositionShellLayoutResult result =
        adapter.BuildShellLayout(*snapshot,
                                 m_host->GetCommandRegistry(),
                                 m_layout);
    if (result.usedComposition)
    {
        m_layout = std::move(result.layout);
        m_activeToolbarCommands.clear();
        for (const MenuItemDescriptor& item : m_layout.mainToolbarItems)
        {
            if (!item.commandId.empty())
            {
                m_activeToolbarCommands.push_back(item.commandId);
            }
        }
    }
    MergeCompositionShellDiagnostics(std::move(result.diagnostics));
    return result.usedComposition;
}

bool EditorShell::ApplyCompositionShortcuts()
{
    const ResolvedEditorCompositionSnapshot* snapshot =
        GetUsableCompositionSnapshot();
    if (snapshot == nullptr)
    {
        return false;
    }

    EditorCompositionShellAdapter adapter;
    MergeCompositionShellDiagnostics(
        adapter.ApplyShortcuts(*snapshot,
                               m_host->GetCommandRegistry(),
                               m_host->GetShortcutManager()));
    return true;
}

bool EditorShell::ApplyCompositionPanelVisibility()
{
    const ResolvedEditorCompositionSnapshot* snapshot =
        GetUsableCompositionSnapshot();
    if (snapshot == nullptr)
    {
        return false;
    }

    m_compositionShellDiagnostics.erase(
        std::remove_if(m_compositionShellDiagnostics.begin(),
                       m_compositionShellDiagnostics.end(),
                       [](const EditorDiagnostic& diagnostic)
                       {
                           return diagnostic.code ==
                                  "CompositionShell.MissingPanelImplementation";
                       }),
        m_compositionShellDiagnostics.end());

    EditorCompositionShellAdapter adapter;
    MergeCompositionShellDiagnostics(
        adapter.ValidateRegisteredPanels(*snapshot, GetRegisteredPanelIds()));

    for (const auto& panel : m_panels)
    {
        const std::optional<bool> visible =
            GetCompositionPanelVisibility(panel->GetPanelId());
        m_window->SetPanelVisible(panel->GetPanelId(),
                                  visible.value_or(false));
    }
    return true;
}

void EditorShell::MergeCompositionShellDiagnostics(
    std::vector<EditorDiagnostic> diagnostics)
{
    for (EditorDiagnostic& diagnostic : diagnostics)
    {
        auto it = std::find_if(m_compositionShellDiagnostics.begin(),
                               m_compositionShellDiagnostics.end(),
                               [&diagnostic](const EditorDiagnostic& existing)
                               {
                                   return SameDiagnosticIdentity(existing,
                                                                 diagnostic);
                               });
        if (it == m_compositionShellDiagnostics.end())
        {
            m_compositionShellDiagnostics.push_back(std::move(diagnostic));
        }
    }

    m_host->GetEditorDiagnosticsService().ReplaceSource(
        kCompositionShellDiagnosticSource,
        m_compositionShellDiagnostics);
}

const ResolvedEditorCompositionSnapshot*
EditorShell::GetUsableCompositionSnapshot() const
{
    if (m_host == nullptr ||
        !m_host->GetCompositionSession().IsUsable() ||
        !m_host->GetCompositionSession().Snapshot().has_value())
    {
        return nullptr;
    }

    return &*m_host->GetCompositionSession().Snapshot();
}

std::vector<std::string> EditorShell::GetRegisteredPanelIds() const
{
    std::vector<std::string> ids;
    ids.reserve(m_panels.size());
    for (const auto& panel : m_panels)
    {
        ids.push_back(panel->GetPanelId());
    }
    return ids;
}

std::optional<bool> EditorShell::GetCompositionPanelVisibility(
    const std::string& panelId) const
{
    const ResolvedEditorCompositionSnapshot* snapshot =
        GetUsableCompositionSnapshot();
    if (snapshot == nullptr)
    {
        return std::nullopt;
    }

    auto it = std::find_if(snapshot->panels.begin(),
                           snapshot->panels.end(),
                           [&panelId](const ResolvedPanelDefinition& panel)
                           {
                               return panel.definition.id == panelId;
                           });
    if (it == snapshot->panels.end())
    {
        return false;
    }

    return it->visible;
}

UIDockArea EditorShell::ResolveCompositionDockArea(const std::string& panelId,
                                                   UIDockArea fallback) const
{
    const ResolvedEditorCompositionSnapshot* snapshot =
        GetUsableCompositionSnapshot();
    if (snapshot == nullptr)
    {
        return fallback;
    }

    auto it = std::find_if(snapshot->panels.begin(),
                           snapshot->panels.end(),
                           [&panelId](const ResolvedPanelDefinition& panel)
                           {
                               return panel.definition.id == panelId;
                           });
    if (it == snapshot->panels.end())
    {
        return fallback;
    }

    if (it->placement == "left")
        return UIDockArea::Left;
    if (it->placement == "right")
        return UIDockArea::Right;
    if (it->placement == "top")
        return UIDockArea::Top;
    if (it->placement == "bottom")
        return UIDockArea::Bottom;
    if (it->placement == "center")
        return UIDockArea::Center;
    if (it->placement == "floating")
        return UIDockArea::Floating;
    return fallback;
}

void EditorShell::BuildDefaultLayout()
{
    // `MenuDescriptor`/`MenuItemDescriptor` both come from `Shell/ShellLayout.h`.
    // Positional initialisers below match the struct layouts:
    //   MenuDescriptor      { title,    items }
    //   MenuItemDescriptor  { label, commandId, shortcut, separator }
    // A separator entry sets `separator = true` and leaves label/cmd/shortcut empty.

    // ── File menu ─────────────────────────────────────────────────────────────
    MenuDescriptor file;
    file.title = "File";
    file.items = {
        { "New Project…",    "saga.command.file.new_project",   "Ctrl+N",       false },
        { "Open Project…",   "saga.command.file.open_project",  "Ctrl+O",       false },
        { "Save All",        "saga.command.file.save",          "Ctrl+S",       false },
        { "",                "",                                "",             true  },
        { "New 2D Scene…",   "saga.command.file.new_scene_2d",  "",             false },
        { "New 3D Scene…",   "saga.command.file.new_scene_3d",  "",             false },
        { "",                "",                                "",             true  },
        { "Project Settings…", "saga.command.file.project_settings", "",        false },
        { "Export Game…",    "saga.command.file.export_game",   "",             false },
    };
    if (m_canReturnHome)
        file.items.push_back(
            { "Close Project", "saga.command.file.close_project", "", false });
    file.items.push_back({ "", "", "", true });
    file.items.push_back(
        { "Exit", "saga.command.file.exit", "", false });

    // ── Edit menu ─────────────────────────────────────────────────────────────
    MenuDescriptor edit;
    edit.title = "Edit";
    edit.items = {
        { "Undo",            "saga.command.edit.undo",          "Ctrl+Z",       false },
        { "Redo",            "saga.command.edit.redo",          "Ctrl+Shift+Z", false },
    };

    // ── View menu ─────────────────────────────────────────────────────────────
    MenuDescriptor view;
    view.title = "View";
    view.items = ViewMenuItems(true);
    // ── Play menu ─────────────────────────────────────────────────────────────
    MenuDescriptor play;
    play.title = "Play";
    play.items = {
        { "Play",               "saga.command.world.play",        "F5",         false },
        { "Check Game",         "saga.command.world.check",       "",           false },
        { "", "", "", true },
        { "Single Player",      "saga.command.world.play_single", "",           false },
        { "Server + 2 Players", "saga.command.world.play_server", "",           false },
        { "", "", "", true },
    };
    for (const PlayerRangeChoice& choice : kPlayerRanges)
        play.items.push_back({choice.label, choice.commandId, "", false});
    MenuDescriptor authoring;
    authoring.title = "Layout";
    authoring.items = {
        { "Save Current Workspace", "saga.command.workspace.save", "", false },
        { "Reset Current Workspace", "saga.command.workspace.reset_current", "", false },
        { "Reset Saga Studio Layout", "saga.command.workspace.reset_layout", "", false },
    };
    m_layout.menus = { file, edit, view, play, authoring };
    m_layout.mainToolbarItems = {
        { "Play", "saga.command.world.play", "", false },
    };
}

} // namespace SagaEditor
