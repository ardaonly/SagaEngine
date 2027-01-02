// SPDX-License-Identifier: MPL-2.0
/// @file EditorShellDefaultPanels.cpp
/// @brief The editor shell's default panels, how they are wired together, and
///        the status bar and command states that follow them.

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
#include "SagaEditor/Kit/CharacterPicture.h"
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

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <cctype>
#include <filesystem>
#include <memory>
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
// Where each behavior's Settings, Blocks or C# choice is kept, by its
// module id written with plain characters only.
constexpr const char* kBehaviorDepthSettingPrefix = "Editor/BehaviorDepth/v1/";

[[nodiscard]] std::string BehaviorDepthKey(const std::string& moduleId)
{
    std::string key = kBehaviorDepthSettingPrefix;
    for (const char c : moduleId)
        key += (std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '.') ? c : '_';
    return key;
}

/// The animations of the selected character, or of the one a selected model
/// belongs to. They are read once, until another character is selected.
[[nodiscard]] InspectorPanel::ModelAnimationSource CharacterAnimationSource(EditorDocumentWorkspace& workspace)
{
    struct Last
    {
        std::string rig;
        std::filesystem::path root;
        std::shared_ptr<const ModelAnimationClips> clips;
    };
    return [&workspace, last = std::make_shared<Last>(), none = std::make_shared<const ModelAnimationClips>()](
               const SceneDocument& scene, const SceneEntityReadModel& entity)
               -> std::shared_ptr<const ModelAnimationClips>
    {
        const auto rigOf = [](const SceneEntityReadModel* object) -> std::string
        {
            if (object)
                for (const auto& component : object->components)
                    if (component.type == "CharacterAnimation")
                        return nlohmann::json::parse(component.canonicalProperties).value("rigAssetId", std::string{});
            return {};
        };
        const bool model = std::any_of(entity.components.begin(), entity.components.end(),
            [](const auto& component) { return component.type == "MeshRenderer"; });
        auto rig = rigOf(&entity);
        if (rig.empty() && model && entity.parentEntityId) rig = rigOf(scene.FindEntity(*entity.parentEntityId));
        if (rig.empty() || !workspace.Project()) return nullptr;
        const std::filesystem::path root = workspace.Project()->rootPath;
        if (last->rig != rig || last->root != root)
        {
            auto read = ReadProjectRig(root, rig);
            *last = {rig, root, read ? std::make_shared<const ModelAnimationClips>(ModelAnimationClips{
                std::move(read->clips), std::move(read->skeleton)}) : nullptr};
        }
        return last->clips ? last->clips : none;
    };
}

} // namespace

// ─── Internals ────────────────────────────────────────────────────────────────

void EditorShell::RegisterDefaultPanels()
{
    auto hierarchy = std::make_unique<HierarchyPanel>();
    auto* hierarchyPanel = hierarchy.get();
    hierarchy->SetDocumentWorkspace(&m_host->GetDocumentWorkspace());
    hierarchy->SetUndoRedoStack(&m_host->GetUndoRedoStack());
    hierarchy->SetSelectionManager(&m_host->GetSelectionManager());
    hierarchy->SetNewSceneAction([this](SceneDimension dimension) { NewScene(dimension); });
    hierarchy->SetStartSceneAction([this](const std::string& sceneId)
    {
        const auto problem = m_host->GetDocumentWorkspace().SetStartScene(sceneId);
        if (!problem.empty())
        {
            m_window->SetStatusMessage(problem);
            return;
        }
        // The scene list in the project file changed, so the lock follows it.
        if (auto* panel = dynamic_cast<PackagesPanel*>(FindPanel("saga.panel.packages")))
            panel->OpenOrRefresh();
        m_window->SetStatusMessage("An exported game now starts in this scene.");
    });
    // During a server Play the game measures what each object sends.
    hierarchy->SetNetworkCostSource([this] { return CurrentPlaySession(); });
    RegisterPanel(std::move(hierarchy), UIDockArea::Left);
    auto kit = std::make_unique<KitPanel>();
    kit->SetCommandRunner([this](const std::string& commandId)
    {
        if (m_host)
            (void)m_host->GetCommandDispatcher().Dispatch(commandId);
    });
    kit->SetDocumentWorkspace(&m_host->GetDocumentWorkspace());
    kit->SetUndoRedoStack(&m_host->GetUndoRedoStack());
    kit->SetSelectionManager(&m_host->GetSelectionManager());
    RegisterPanel(std::move(kit), UIDockArea::Left);
    auto viewport = std::make_unique<WorldViewportPanel>();
    viewport->SetContentListener([this](const std::filesystem::path& root)
    {
        if (auto* panel = dynamic_cast<KitPanel*>(FindPanel("saga.panel.kit")))
            panel->SetPictureContent(root);
    });
    viewport->SetDocumentWorkspace(&m_host->GetDocumentWorkspace());
    viewport->SetSelectionManager(&m_host->GetSelectionManager());
    viewport->SetUndoRedoStack(&m_host->GetUndoRedoStack());
    // The scene bar's 2D/3D choice runs the same command as the menus.
    viewport->SetCommandRunner([this](const std::string& commandId)
    {
        if (m_host)
            (void)m_host->GetCommandDispatcher().Dispatch(commandId);
    });
    auto* viewportPanel = viewport.get();
    RegisterPanel(std::move(viewport), UIDockArea::Center);
    auto inspector = std::make_unique<InspectorPanel>();
    inspector->SetDocumentWorkspace(&m_host->GetDocumentWorkspace());
    inspector->SetSelectionManager(&m_host->GetSelectionManager());
    inspector->SetUndoRedoStack(&m_host->GetUndoRedoStack());
    inspector->SetModelAnimationSource(CharacterAnimationSource(m_host->GetDocumentWorkspace()));
    inspector->SetEditAppearanceHandler([this](const std::string& entityId)
    {
        if (auto* panel = dynamic_cast<KitPanel*>(FindPanel("saga.panel.kit")))
            panel->EditAppearance(entityId);
    }, [this]
    {
        if (auto* panel = dynamic_cast<KitPanel*>(FindPanel("saga.panel.kit")))
            panel->RefreshCanvas();
    });
    auto* inspectorPanel = inspector.get();
    RegisterPanel(std::move(inspector), UIDockArea::Right);
    auto sources = std::make_unique<AssetBrowserPanel>();
    sources->SetDocumentWorkspace(&m_host->GetDocumentWorkspace());
    auto* sourcesPanel = sources.get();
    RegisterPanel(std::move(sources), UIDockArea::Bottom);
    auto codeBox = std::make_unique<CodeBoxPanel>();
    codeBox->SetDocumentWorkspace(&m_host->GetDocumentWorkspace());
    codeBox->SetUndoRedoStack(&m_host->GetUndoRedoStack());
    codeBox->SetCommandDispatcher(&m_host->GetCommandDispatcher());
    codeBox->SetAnalysisCoordinator(&m_host->GetScriptAnalysisCoordinator());
    codeBox->SetProjectionSession(&m_host->GetScriptProjectionSession());
    codeBox->SetLanguageServiceSession(&m_host->GetSagaScriptLanguageServiceSession());
    // High or low blocks are a personal choice.
    codeBox->SetOnBlockDepthChosen([this](const std::string& depth)
    {
        if (m_host)
            (void)m_host->GetEditorPreferences().SetBlockDepth(depth);
    });
    // "Add package" under the blocks' list opens the packages.
    codeBox->SetOpenPackages([this]
    { (void)m_host->GetCommandDispatcher().Dispatch("saga.command.view.packages"); });
    auto* codeBoxPanel = codeBox.get();
    m_codeBoxPanel = codeBoxPanel;
    // "Show range in scene" draws a distance setting as a ring in the scene.
    inspectorPanel->SetShowRangeHandler([this](const std::string& entityId, std::optional<float> meters)
    {
        if (auto* viewport = dynamic_cast<WorldViewportPanel*>(FindPanel("saga.panel.viewport")))
            viewport->ShowRange(entityId, meters);
    });
    // The object a block's list is on is marked in the scene.
    codeBoxPanel->SetOnPointAtObject([this](const std::string& entityId)
    {
        if (auto* viewport = dynamic_cast<WorldViewportPanel*>(FindPanel("saga.panel.viewport")))
            viewport->PointAt(entityId);
    });
    inspectorPanel->SetOpenScriptHandler([this, codeBoxPanel](CSharpSourceDocument& script)
    {
        codeBoxPanel->OpenScript(script);
        if (!m_window) return;
        m_window->SetPanelVisible(codeBoxPanel->GetPanelId(), true);
        m_window->FocusPanel(codeBoxPanel->GetPanelId());
    });
    // Each behavior keeps how deep it is worked on: with its settings in
    // Properties, or as blocks or C# in the Code Box under the scene.
    inspectorPanel->SetBehaviorDepthHandlers(
        [this](const std::string& moduleId)
        {
            return m_host ? m_host->GetSettingsStore().GetString(BehaviorDepthKey(moduleId), "settings")
                          : std::string("settings");
        },
        [this, codeBoxPanel](CSharpSourceDocument* script, const std::string& moduleId,
                             const std::string& depth)
        {
            if (!m_host || !m_window) return;
            auto& settings = m_host->GetSettingsStore();
            settings.SetString(BehaviorDepthKey(moduleId), depth);
            settings.Flush();
            if (depth == "settings" || !script)
            {
                // Its settings are enough: the drawer closes and the scene has the room.
                m_window->SetPanelVisible(codeBoxPanel->GetPanelId(), false);
                return;
            }
            codeBoxPanel->OpenScript(*script);
            codeBoxPanel->ChooseView(depth);
            m_window->SetPanelVisible(codeBoxPanel->GetPanelId(), true);
            m_window->FocusPanel(codeBoxPanel->GetPanelId());
        });
    // The blocks' "+ New script" gives the selected object another C# file.
    codeBoxPanel->SetOnNewScript([inspectorPanel] { return inspectorPanel->AddNewScript(); });
    // The bin beside a listed script takes it off the selected object.
    codeBoxPanel->SetOnRemoveScript([inspectorPanel](CSharpSourceDocument& script)
    { return inspectorPanel->RemoveScriptFromSelected(script); });
    // Delete Script takes the script off every object that runs it, then
    // out of the project; the Code Box asks first, over itself.
    codeBoxPanel->SetOnDeleteScript({}, [this, inspectorPanel](CSharpSourceDocument& script) -> std::string
    {
        if (!m_host) return "Open a project first.";
        if (auto failure = inspectorPanel->RemoveScriptEverywhere(script); !failure.empty()) return failure;
        return m_host->GetDocumentWorkspace().DeleteScript(script);
    });
    // An event's blocks let go on an object in Objects are copied to the
    // script it runs first, or to a new one named after it.
    codeBoxPanel->SetOnStackLetGo([this, hierarchyPanel, inspectorPanel, codeBoxPanel](
        int x, int y, const std::string& event, const std::string& code) -> std::string
    {
        const auto target = hierarchyPanel->ObjectAt(x, y);
        if (!target) return {};
        CSharpSourceDocument* script = nullptr;
        if (auto failure = inspectorPanel->ScriptForObject(*target, script); !failure.empty()) return failure;
        if (auto failure = codeBoxPanel->CopyBlocksInto(*script, event, code); !failure.empty()) return failure;
        std::string name = *target;
        if (const auto* scene = m_host->GetDocumentWorkspace().ActiveScene())
            if (const auto* entity = scene->FindEntity(*target)) name = entity->name;
        return "Copied the blocks to " + name + ".";
    });
    // The selected object's scripts are listed above its blocks.
    inspectorPanel->SetObjectScriptsHandler([this, codeBoxPanel, inspectorPanel](std::vector<CSharpSourceDocument*> scripts)
    {
        m_selectedScripts = scripts;
        codeBoxPanel->SetSelectedObject(inspectorPanel->SelectedObjectId());
        codeBoxPanel->SetObjectScripts(std::move(scripts));
        SyncBehaviorLine();
    });
    codeBoxPanel->SetOnShownChanged([this](bool shown)
    {
        m_codeBoxShown = shown;
        SyncBehaviorLine();
    });
    // The link under a behavior's settings opens its C# at the setting's line.
    inspectorPanel->SetOpenScriptLineHandler([this, codeBoxPanel](CSharpSourceDocument& script, std::uint32_t line)
    {
        codeBoxPanel->OpenScript(script);
        codeBoxPanel->RevealLine(line);
        if (!m_window) return;
        m_window->SetPanelVisible(codeBoxPanel->GetPanelId(), true);
        m_window->FocusPanel(codeBoxPanel->GetPanelId());
    });
    // The Project panel opens a scene, a script in the Code Box, and Packages.
    sourcesPanel->SetOpenSceneHandler([this](const std::string& sceneId)
    {
        if (m_host->GetDocumentWorkspace().SetActiveScene(sceneId))
            m_host->GetSelectionManager().ClearSelection();
    });
    sourcesPanel->SetOpenScriptHandler([this, codeBoxPanel](CSharpSourceDocument& script)
    {
        codeBoxPanel->OpenScript(script);
        if (!m_window) return;
        m_window->SetPanelVisible(codeBoxPanel->GetPanelId(), true);
        m_window->FocusPanel(codeBoxPanel->GetPanelId());
    });
    sourcesPanel->SetOpenPackagesHandler([this]
    {
        if (!m_window) return;
        m_window->SetPanelVisible("saga.panel.packages", true);
        m_window->FocusPanel("saga.panel.packages");
    });
    inspectorPanel->SetFindReferencesHandler([this, codeBoxPanel](CSharpSourceDocument& script, const std::string& symbol)
    {
        codeBoxPanel->OpenScript(script);
        if (m_window)
        {
            m_window->SetPanelVisible(codeBoxPanel->GetPanelId(), true);
            m_window->FocusPanel(codeBoxPanel->GetPanelId());
        }
        (void)codeBoxPanel->FindReferences(symbol);
    });
    m_host->GetCommandRegistry().Register({"saga.command.script.analyze", "Analyze C#", "Script",
        [codeBoxPanel] { codeBoxPanel->Analyze(); }});
    m_host->GetCommandRegistry().Register({"saga.command.script.cancel", "Cancel Analysis", "Script",
        [codeBoxPanel] { codeBoxPanel->CancelAnalysis(); }});
    m_host->GetCommandRegistry().Register({"saga.command.script.definition", "Go to Definition", "Script",
        [codeBoxPanel] { codeBoxPanel->RequestDefinition(); }});
    m_host->GetCommandRegistry().Register({"saga.command.script.references", "Find References", "Script",
        [codeBoxPanel] { codeBoxPanel->RequestReferences(); }});
    m_host->GetCommandRegistry().Register({"saga.command.script.symbols", "Document Symbols", "Script",
        [codeBoxPanel] { codeBoxPanel->RequestSymbols(); }});
    m_host->GetCommandRegistry().Register({"saga.command.script.restart_language_service", "Restart Language Service", "Script",
        [this] { m_host->GetSagaScriptLanguageServiceSession().Restart(); }});
    RegisterPanel(std::move(codeBox), UIDockArea::Bottom);

    auto problems = std::make_unique<ProblemsPanel>();
    problems->SetDiagnosticsService(&m_host->GetEditorDiagnosticsService());
    problems->SetLocationActivated([this](const EditorDiagnosticLocation& location)
    { (void)ShowSourceLocation(location); });
    problems->SetRetry([this] { (void)m_host->GetCommandDispatcher().Dispatch("saga.command.world.play"); });
    RegisterPanel(std::move(problems), UIDockArea::Bottom);
    auto packages = std::make_unique<PackagesPanel>();
    packages->SetCatalog(&m_host->GetPackageStateCatalog());
    packages->SetReadiness(&m_host->GetProjectReadinessSession());
    packages->SetWorkflow(&m_host->GetPackageModuleWorkflow());
    packages->SetController(&m_host->GetPackageWorkflowController());
    packages->SetCommandDispatcher(&m_host->GetCommandDispatcher());
    packages->SetOpenSourceHandler([this](const std::string& path, int line)
    { (void)ShowSourceLocation({path, line, 0}); });
    RegisterPanel(std::move(packages), UIDockArea::Bottom);
    auto performance = std::make_unique<PerformanceTransitionPanel>();
    performance->SetWorkspace(&m_host->GetDocumentWorkspace());
    performance->SetRuntimeExecutable(m_runtimeExecutable);
    RegisterPanel(std::move(performance), UIDockArea::Bottom);
    auto console = std::make_unique<ConsolePanel>();
    auto* consolePanel = console.get();
    RegisterPanel(std::move(console), UIDockArea::Bottom);
    // The viewport outlives the panel: both are owned here and the viewport
    // was registered first.
    auto gpuTimings = GpuTimingsPanel::Create();
    gpuTimings->SetSource([viewportPanel] { return viewportPanel->GpuTimings(); });
    RegisterPanel(std::move(gpuTimings), UIDockArea::Bottom);
    auto localSession = LocalSessionPanel::Create();
    localSession->SetSource([this] { return CurrentPlaySession(); });
    localSession->SetSelectionManager(&m_host->GetSelectionManager());
    localSession->SetDocumentWorkspace(&m_host->GetDocumentWorkspace());
    RegisterPanel(std::move(localSession), UIDockArea::Bottom);
    RegisterPanel(ReplayTimelinePanel::Create(), UIDockArea::Bottom);
    // The console keeps a running record of what the status bar only shows
    // for a moment: every editor notification, oldest first.
    for (const EditorNotification& past : m_host->GetEditorNotificationCenter().Recent())
        if (!past.message.empty())
            consolePanel->Log(past.severity == EditorNotificationSeverity::Error
                ? LogSeverity::Error
                : past.severity == EditorNotificationSeverity::Warning
                    ? LogSeverity::Warning : LogSeverity::Info, past.message);
}

void EditorShell::WireNotificationSink()
{
    m_notificationSubscription =
        m_host->GetEditorNotificationCenter().Subscribe(
            [this](const EditorNotification& notification)
            {
                if (m_window != nullptr && !notification.message.empty())
                {
                    m_window->SetStatusMessage(notification.message);
                }
                if (notification.message.empty())
                    return;
                if (auto* console = dynamic_cast<ConsolePanel*>(
                        FindPanel("saga.panel.console")))
                {
                    const LogSeverity severity =
                        notification.severity == EditorNotificationSeverity::Error
                            ? LogSeverity::Error
                            : notification.severity == EditorNotificationSeverity::Warning
                                ? LogSeverity::Warning : LogSeverity::Info;
                    console->Log(severity, notification.detail.empty()
                        ? notification.message
                        : notification.message + " " + notification.detail);
                }
            });
}

void EditorShell::OfferRecovery()
{
    if (!m_projectWorkflowController)
        return;
    if (m_projectWorkflowController->OfferRecovery() && m_window)
        m_window->SetStatusMessage("Recovered your unsaved changes. Save to keep them.");
    SyncWorkflowCommandState();
}

void EditorShell::SyncBehaviorLine()
{
    auto* viewport = m_host ? dynamic_cast<WorldViewportPanel*>(FindPanel("saga.panel.viewport")) : nullptr;
    if (!viewport || !m_codeBoxPanel) return;
    // An open Code Box shows the behaviors itself.
    if (m_codeBoxShown || m_selectedScripts.empty())
    {
        viewport->SetBehaviorLine({}, {}, {});
        return;
    }
    // Only scripts the open project still holds; a closed project's are gone.
    const auto held = [this](const CSharpSourceDocument* candidate)
    {
        for (const auto& open : m_host->GetDocumentWorkspace().Scripts())
            if (open.get() == candidate) return true;
        return false;
    };
    std::erase_if(m_selectedScripts, [&held](CSharpSourceDocument* candidate) { return !held(candidate); });
    if (m_selectedScripts.empty())
    {
        viewport->SetBehaviorLine({}, {}, {});
        return;
    }
    CSharpSourceDocument* script = m_selectedScripts.front();
    const std::filesystem::path path = script->Snapshot().canonicalSourcePath;
    std::string behavior = path.stem().string();
    if (m_selectedScripts.size() > 1)
        behavior += " and " + std::to_string(m_selectedScripts.size() - 1) +
            (m_selectedScripts.size() == 2 ? " more behavior" : " more behaviors");
    std::string name = SelectedObjectName();
    if (name.empty()) name = "This object";
    viewport->SetBehaviorLine(name + " runs " + behavior, "Open its blocks", [this, path]
    {
        if (!m_window || !m_codeBoxPanel || !m_host) return;
        CSharpSourceDocument* script = nullptr;
        for (const auto& open : m_host->GetDocumentWorkspace().Scripts())
            if (open->Snapshot().canonicalSourcePath == path) script = open.get();
        if (!script) return;
        m_codeBoxPanel->OpenScript(*script);
        m_codeBoxPanel->ChooseView("blocks");
        m_window->SetPanelVisible(m_codeBoxPanel->GetPanelId(), true);
        m_window->FocusPanel(m_codeBoxPanel->GetPanelId());
    });
}

std::string EditorShell::SelectedObjectName() const
{
    const auto* scene = m_host ? m_host->GetDocumentWorkspace().ActiveScene() : nullptr;
    if (!scene) return {};
    const auto& picked = m_host->GetSelectionManager().GetAll();
    if (picked.size() != 1) return {};
    for (const auto& entity : scene->Entities())
        if (SceneSelectionId(scene->SceneId(), entity.entityId) == picked.front())
            return entity.name.empty() ? entity.entityId : entity.name;
    return {};
}

void EditorShell::SyncStatusBar(RuntimePlayState runtimeState, const SceneDocument* scene)
{
    // What the editor is doing.
    switch (runtimeState)
    {
        case RuntimePlayState::Preparing:
        case RuntimePlayState::Starting:
            m_window->SetStatusState(UIStatusState::Working, "Starting the game");
            break;
        case RuntimePlayState::Running:
            m_window->SetStatusState(UIStatusState::Playing, "Playing");
            break;
        case RuntimePlayState::Stopping:
            m_window->SetStatusState(UIStatusState::Working, "Stopping");
            break;
        case RuntimePlayState::Failed:
            m_window->SetStatusState(UIStatusState::Problem, "Run failed");
            break;
        default:
            // A check asked for by hand shows it is working, so it never
            // looks as if nothing happened.
            if (m_gameCheck && !m_gameCheckQuiet)
                m_window->SetStatusState(UIStatusState::Working, "Checking the game");
            else m_window->SetStatusState(UIStatusState::Ready, "Ready");
            break;
    }

    // Where the creator is: the scene, then the selected object.
    std::string context;
    if (scene)
    {
        context = scene->SceneId();
        if (!context.empty())
            context[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(context[0])));
        const auto& selection = m_host->GetSelectionManager();
        const auto& picked = selection.GetAll();
        if (picked.size() > 1)
            context += " / " + std::to_string(picked.size()) + " objects";
        else if (picked.size() == 1)
        {
            const auto& entities = scene->Entities();
            const auto matches = [&](std::size_t index)
            {
                return SceneSelectionId(scene->SceneId(), entities[index].entityId) == picked.front();
            };
            // Keep no entity pointers. A rename reads the latest name and a reorder
            // or scene switch falls back to the normal search.
            if (m_statusEntityIndex >= entities.size() || !matches(m_statusEntityIndex))
            {
                m_statusEntityIndex = 0;
                while (m_statusEntityIndex < entities.size() && !matches(m_statusEntityIndex))
                    ++m_statusEntityIndex;
            }
            if (m_statusEntityIndex < entities.size())
            {
                const auto& entity = entities[m_statusEntityIndex];
                context += " / " + (entity.name.empty() ? entity.entityId : entity.name);
            }
        }
    }
    // The code being worked on: the file, the method and the line of the
    // chosen block or of the cursor.
    if (m_codeBoxPanel)
        if (auto place = m_codeBoxPanel->CodePlace(); !place.empty()) context = std::move(place);
    m_window->SetStatusContext(context);

    // The keys that help next.
    const bool playing = runtimeState == RuntimePlayState::Running ||
        runtimeState == RuntimePlayState::Starting || runtimeState == RuntimePlayState::Preparing;
    // With technical details on, it sums up the code checks instead.
    std::string summary;
    if (scene && !playing && m_technicalDetails)
        if (const auto* problems = dynamic_cast<const ProblemsPanel*>(FindPanel("saga.panel.problems")))
            summary = ProblemSummary(problems->Counts(),
                m_host->GetSagaScriptLanguageServiceSession().State() == LanguageServiceState::Ready);
    m_window->SetStatusHint(!scene ? std::string{} : !summary.empty() ? summary :
        playing ? "F5  Stop" : "F5  Play");

    // While the game runs, the keys that play it, read once per Play from
    // the project's controls.
    if (runtimeState == RuntimePlayState::Running && m_runtimeProcessController)
    {
        const auto session = m_runtimeProcessController->Snapshot().playSessionId;
        if (session != m_controlsSession)
        {
            m_controlsSession = session;
            PlayControlsHint hint;
            const auto& maps = m_host->GetDocumentWorkspace().InputMaps();
            if (!maps.empty()) hint = PlayControlsFromInputMap(maps.front()->Text());
            m_window->SetStatusControls(hint.keys, hint.words);
        }
    }
    else if (!m_controlsSession.empty())
    {
        m_controlsSession.clear();
        m_window->SetStatusControls({}, {});
    }
}

void EditorShell::SyncWorkflowCommandState()
{
    if (!m_host || !m_window)
        return;

    auto& workspace = m_host->GetDocumentWorkspace();
    const bool projectOpen = workspace.IsOpen();
    const bool dirty = projectOpen && workspace.HasDirtyDocuments();
    m_host->GetProjectReadinessSession().SetDirty(dirty);
    if (dirty != m_lastDirty)
    {
        m_lastDirty = dirty;
        if (m_dirtyChanged)
            m_dirtyChanged(dirty);
    }
    const RuntimePlayState runtimeState = m_runtimeProcessController
        ? m_runtimeProcessController->CurrentPlayState()
        : RuntimePlayState::Idle;
    if (runtimeState == RuntimePlayState::Failed) ReportPlayFailure();
    ReportPlayWarnings();
    // A new Play hides the last one's problem strip.
    if (runtimeState == RuntimePlayState::Preparing || runtimeState == RuntimePlayState::Starting ||
        runtimeState == RuntimePlayState::Running)
        if (auto* viewport = dynamic_cast<WorldViewportPanel*>(FindPanel("saga.panel.viewport")))
            if (viewport->PlayProblemShown()) viewport->HidePlayProblem();
    // Restart: once the game has stopped, Play starts it again.
    if (m_restartAfterStop && runtimeState != RuntimePlayState::Preparing &&
        runtimeState != RuntimePlayState::Starting && runtimeState != RuntimePlayState::Running &&
        runtimeState != RuntimePlayState::Stopping)
    {
        m_restartAfterStop = false;
        if (m_host) (void)m_host->GetCommandDispatcher().Dispatch("saga.command.world.play");
        return;
    }
    const bool exporting = m_gameExport.valid();
    if (exporting) FinishGameExport();
    if (m_gameCheck) PollGameCheck();
    if (!m_afterPackagesCommand.empty()) RunAfterPackages();
    const bool playTransition =
        runtimeState == RuntimePlayState::Preparing ||
        runtimeState == RuntimePlayState::Starting ||
        runtimeState == RuntimePlayState::Stopping;
    const bool playActive =
        runtimeState == RuntimePlayState::Preparing ||
        runtimeState == RuntimePlayState::Starting ||
        runtimeState == RuntimePlayState::Running ||
        runtimeState == RuntimePlayState::Stopping;
    if (m_quietCheckDue && std::chrono::steady_clock::now() >= *m_quietCheckDue)
    {
        // An edit since the save waits for the next save; Play or an
        // export in the way only delays the check.
        if (!projectOpen || dirty) m_quietCheckDue.reset();
        else if (!playActive && !m_gameCheck && !m_gameExport.valid() && m_afterPackagesCommand.empty() &&
                 !m_host->GetPackageWorkflowController().RefreshWaitsForSave() &&
                 !m_host->GetPackageWorkflowController().Snapshot().active &&
                 m_host->GetProjectReadinessSession().CanPlayOrBuild())
        {
            m_quietCheckDue.reset();
            StartGameCheck(true);
        }
    }

    const auto setEnabled = [this](const std::string& id, bool enabled)
    {
        m_host->GetCommandRegistry().SetEnabled(id, enabled);
        m_window->SetCommandEnabled(id, enabled);
    };
    setEnabled("saga.command.file.save", dirty);
    setEnabled("saga.command.file.export_game", projectOpen && !m_gameExport.valid());
    setEnabled("saga.command.file.project_settings", projectOpen);
    setEnabled("saga.command.edit.undo", m_host->GetUndoRedoStack().CanUndo());
    setEnabled("saga.command.edit.redo", m_host->GetUndoRedoStack().CanRedo());
    // Play is also the Stop button while the game runs.
    // Packages that aren't ready don't grey Play out: pressing it gets them
    // ready and starts the game, or says why it can't.
    // The one rule for a grey Play lives in PlayAvailabilityFor; the button
    // shows its reason.
    const auto availability = PlayAvailabilityFor(projectOpen, runtimeState);
    setEnabled("saga.command.world.play", availability.enabled);
    setEnabled("saga.command.world.check", availability.enabled);
    m_window->SetPlayUnavailableReason(availability.reason);
    m_window->SetPlayActive(playActive);
    if (const auto* viewport = dynamic_cast<const WorldViewportPanel*>(
            FindPanel("saga.panel.viewport")))
        m_window->SetCommandChecked("saga.command.viewport.preview_sun",
                                    viewport->PreviewSunEnabled());
    const auto* activeScene = projectOpen ? workspace.ActiveScene() : nullptr;
    SyncStatusBar(runtimeState, activeScene);
    setEnabled("saga.command.file.new_scene_2d", projectOpen && !playActive);
    setEnabled("saga.command.file.new_scene_3d", projectOpen && !playActive);
    // The choice applies to the next Play, so it waits while a game runs.
    setEnabled("saga.command.world.play_single", !playActive);
    setEnabled("saga.command.world.play_server", !playActive);
    for (const PlayerRangeChoice& choice : kPlayerRanges)
        setEnabled(choice.commandId, !playActive);
    SyncPlayChoice();
    setEnabled("saga.command.world.stop",
        runtimeState == RuntimePlayState::Preparing ||
        runtimeState == RuntimePlayState::Starting ||
        runtimeState == RuntimePlayState::Running);
    setEnabled("saga.command.world.restart", !m_restartAfterStop &&
        (runtimeState == RuntimePlayState::Starting || runtimeState == RuntimePlayState::Running));
    setEnabled("saga.command.workspace.reset_layout", !playTransition);
    const auto package = m_host->GetPackageWorkflowController().Snapshot();
    const bool packageReady = projectOpen && !package.active &&
        package.state == PackageWorkflowControllerState::Ready;
    setEnabled("saga.command.package.enable_module", packageReady);
    setEnabled("saga.command.package.disable_module", packageReady);
    setEnabled("saga.command.package.retry_refresh", package.canRetry);
    setEnabled("saga.command.package.recover_transaction",
        package.state == PackageWorkflowControllerState::RecoveryRequired);
    setEnabled("saga.command.package.undo", package.canUndo);
    setEnabled("saga.command.package.redo", package.canRedo);
    if (auto* packagePanel = dynamic_cast<PackagesPanel*>(
            FindPanel("saga.panel.packages")))
        packagePanel->Refresh();
}

} // namespace SagaEditor
