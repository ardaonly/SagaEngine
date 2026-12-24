// SPDX-License-Identifier: MPL-2.0
#include "SagaEditor/Authoring/AuthoringMode.h"
#include "SagaEditor/Settings/IEditorSettingsStore.h"
#include "SagaEditor/Themes/BuiltinThemes.h"

#include <algorithm>
#include <cctype>

namespace SagaEditor
{
namespace
{
std::string Normalized(std::string value)
{
    std::transform(value.begin(), value.end(), value.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value;
}

std::string ThemeForLegacyPersona(const std::string& value)
{
    const std::string id = Normalized(value);
    if (id == "saga.persona.beginner")
        return kSwissLightThemeName;
    if (id == "saga.persona.indie" || id == "saga.persona.custom" ||
        id == "saga.persona.pro" || id == "saga.persona.technical")
        return kSwissDarkThemeName;
    return {};
}

constexpr const char* kHierarchy = "saga.panel.hierarchy";
constexpr const char* kViewport = "saga.panel.viewport";
constexpr const char* kInspector = "saga.panel.inspector";
constexpr const char* kKit = "saga.panel.kit";
constexpr const char* kCodeBox = "saga.panel.code_box";
constexpr const char* kAssets = "saga.panel.assetbrowser";
constexpr const char* kProblems = "saga.panel.problems";
constexpr const char* kPackages = "saga.panel.packages";
constexpr const char* kPerformance = "saga.panel.performance_transition";
constexpr const char* kConsole = "saga.panel.console";
constexpr const char* kGpuTimings = "saga.panel.gpu_timings";
constexpr const char* kReplay = "saga.panel.replay_timeline";
constexpr const char* kLocalSession = "saga.panel.local_session";

constexpr const char* kPlay = "saga.command.world.play";
constexpr const char* kStop = "saga.command.world.stop";
constexpr const char* kSave = "saga.command.file.save";
constexpr const char* kUndo = "saga.command.edit.undo";
constexpr const char* kRedo = "saga.command.edit.redo";

std::vector<EditorWorkMode> BuiltinWorkModes()
{
    EditorWorkMode quick;
    quick.id = "quick-production";
    quick.displayName = "Quick Production";
    quick.shortName = "Quick";
    quick.iconRole = "quick";
    quick.tagline =
        "Blocks and ready-made objects. Technical settings stay out of the way.";
    quick.highlights = {"Scene, object cards and a simple Inspector",
                        "Ready-made parts and art in the Kit",
                        "Blocks you snap together, no code in the way"};
    quick.defaultVisiblePanels = {kKit, kViewport, kInspector};
    quick.defaultCommands = {kPlay, kSave};
    quick.densityPolicy = "comfortable";
    quick.diagnosticPolicy = "essential";
    quick.dockingPolicy = "guided";
    quick.codeBoxView = "blocks";
    quick.blockDepth = "high";
    quick.technicalDetails = false;
    // The Code Box starts closed in Quick, so the scene has the room. Its
    // toolbar button, or a behaviour's Edit, opens it under the scene as blocks.
    quick.toolbarCommands = {kPlay, kStop, kSave, kUndo, kRedo,
                             "saga.command.view.code_box"};
    // The objects are cards in a strip under the scene, as in Scratch, so
    // the scene keeps the whole width between the window edge and the
    // Inspector. The strip is the Kit with the objects as its first tab,
    // so Objects, Kit, Assets and My Kit are one row, as Scratch keeps its
    // library next to the sprites. An opened Code Box sits between the
    // scene and the cards.
    quick.layout.groups = {{"right", {kInspector}, 280},
                           {"bottom", {kCodeBox, kGpuTimings, kReplay}, 260},
                           {"bottom_strip", {kKit}, 170}};
    quick.layout.ownWindowPanels = {kPackages, kPerformance};

    EditorWorkMode balanced;
    balanced.id = "balanced";
    balanced.displayName = "Balanced";
    balanced.shortName = "Balanced";
    balanced.iconRole = "balanced";
    balanced.tagline = "Build from the Kit, open a behavior's blocks under the scene, and its C# one switch away.";
    balanced.highlights = {"The Kit always open beside the scene",
                           "Blocks with their list under the scene",
                           "The C# your blocks write, one switch away"};
    // The scene has the room until a behavior is opened: the Code Box is a
    // drawer under it that opens on a behavior's Edit or the toolbar button.
    balanced.defaultVisiblePanels = {kHierarchy, kKit, kViewport, kInspector};
    balanced.defaultCommands = {kPlay, kSave, "saga.command.view.code_box"};
    balanced.densityPolicy = "standard";
    balanced.diagnosticPolicy = "standard";
    balanced.dockingPolicy = "flexible";
    balanced.codeBoxView = "blocks";
    balanced.blockDepth = "high";
    balanced.technicalDetails = false;
    balanced.toolbarCommands = {kPlay, kStop, kSave, kUndo, kRedo,
                                "saga.command.view.code_box"};
    // Saga Studio, the one editor: the Kit is always open on the left; the
    // objects and their properties are stacked on the right; the code, its
    // problems and the project's files sit under the scene.
    balanced.layout.groups = {{"left", {kKit}, 300},
                              {"right", {kHierarchy}, 300},
                              {"right_below", {kInspector}, 520},
                              {"bottom", {kCodeBox, kProblems, kAssets, kLocalSession, kGpuTimings, kReplay}, 320}};
    balanced.layout.ownWindowPanels = {kPackages, kPerformance};

    EditorWorkMode full;
    full.id = "full-control";
    full.displayName = "Full Control";
    full.shortName = "Full Control";
    full.iconRole = "full";
    full.tagline =
        "Code first, every setting visible. Blocks are there when you want them.";
    full.highlights = {"C# editor first, low-level blocks one tab away",
                       "Problems and Console one tab beside the code",
                       "Packages and Performance open in their own window"};
    // Only panels a game maker reads every day are open; the wide tool
    // pages wait in View and open beside the editor, not inside it.
    full.defaultVisiblePanels = {kHierarchy, kKit, kViewport, kInspector, kCodeBox,
                                 kAssets, kProblems, kConsole};
    full.defaultCommands = {kPlay, kSave, "saga.command.view.code_box",
                            "saga.command.view.problems"};
    full.densityPolicy = "compact";
    full.diagnosticPolicy = "verbose";
    full.dockingPolicy = "advanced";
    full.codeBoxView = "code";
    full.blockDepth = "low";
    full.technicalDetails = true;
    full.toolbarCommands = {kPlay, kStop, kSave, kUndo, kRedo,
                            "saga.command.view.code_box",
                            "saga.command.view.problems"};
    full.layout.groups = {{"left", {kHierarchy, kAssets, kKit}, 260},
                          {"right", {kInspector}, 300},
                          // One zone under the scene: Problems, Console and GPU
                          // Timings are tabs beside the code, so it keeps the room.
                          {"bottom", {kCodeBox, kProblems, kConsole, kLocalSession, kGpuTimings, kReplay}, 340}};
    full.layout.ownWindowPanels = {kPackages, kPerformance};

    return {std::move(quick), std::move(balanced), std::move(full)};
}

std::string JoinNames(const std::vector<std::string>& names)
{
    std::string text;
    for (std::size_t index = 0; index < names.size(); ++index)
    {
        if (index > 0)
            text += index + 1 == names.size() ? " and " : ", ";
        text += names[index];
    }
    return text;
}

std::string CodeBoxViewSentence(const std::string& view)
{
    if (view == "blocks") return "The Code Box shows blocks.";
    if (view == "split") return "The Code Box shows blocks and C# side by side.";
    if (view == "code") return "The Code Box opens on C#.";
    return {};
}
}

std::string AuthoringModeForLegacyPreference(const std::string& value)
{
    const std::string id = Normalized(value);
    if (id == "quick-production" || id == "balanced" || id == "full-control")
        return id;
    if (id.find("advanced") != std::string::npos ||
        id.find("studio") != std::string::npos ||
        id.find("technical") != std::string::npos ||
        id.ends_with(".pro") || id == "pro")
        return "full-control";
    if (id.find("node") != std::string::npos ||
        id.find("explorer") != std::string::npos ||
        id.find("standard") != std::string::npos ||
        id.find("builder") != std::string::npos ||
        id.find("custom") != std::string::npos ||
        id.find("indie") != std::string::npos)
        return "balanced";
    if (id.find("basic") != std::string::npos ||
        id.find("creator") != std::string::npos ||
        id.find("beginner") != std::string::npos)
        return "quick-production";
    return {};
}

std::string CanonicalEditorWorkModeId(const std::string& value)
{
    const std::string id = Normalized(value);
    if (id == "level1") return "quick-production";
    if (id == "level2") return "balanced";
    if (id == "level3") return "full-control";
    return AuthoringModeForLegacyPreference(id);
}

void MigrateLegacyEditorPreferences(IEditorSettingsStore& settings)
{
    if (settings.GetString(EditorWorkModeService::MigrationVersionKey, {}) == "3")
        return;
    std::string mode = CanonicalEditorWorkModeId(
        settings.GetString(EditorWorkModeService::SettingKey, {}));
    if (mode.empty())
    {
        mode = CanonicalEditorWorkModeId(settings.GetString(
            "Editor/AuthoringMode/v1", {}));
    }
    if (mode.empty())
    {
        mode = AuthoringModeForLegacyPreference(
            settings.GetString("profile.activeId", {}));
        if (mode.empty())
            mode = AuthoringModeForLegacyPreference(
                settings.GetString("persona.activeId", {}));
    }
    if (!mode.empty())
        settings.SetString(EditorWorkModeService::SettingKey, mode);
    if (settings.GetString(EditorWorkModeService::AppearanceSettingKey, {}).empty())
    {
        const std::string theme = ThemeForLegacyPersona(
            settings.GetString("persona.activeId", {}));
        if (!theme.empty())
            settings.SetString(EditorWorkModeService::AppearanceSettingKey, theme);
    }
    // Workspace/layout keys are deliberately retained here. Their opaque
    // state belongs to UserWorkspaceService's independently versioned,
    // verified migration rather than work-mode preference migration.
    for (const char* key : {"profile.activeId", "persona.activeId",
             "initialProfileId", "Editor/AuthoringMode/v1"})
        settings.Remove(key);
    settings.SetString(EditorWorkModeService::MigrationVersionKey, "3");
    settings.Flush();
}

bool EditorWorkModeService::Init(IEditorSettingsStore& settings,
                                const std::string& explicitMode,
                                const std::string& legacyProfile)
{
    modes_ = BuiltinWorkModes();
    settings_ = &settings;
    MigrateLegacyEditorPreferences(settings);
    std::string selected = CanonicalEditorWorkModeId(explicitMode);
    if (!explicitMode.empty() && selected.empty()) return false;
    if (selected.empty() && !legacyProfile.empty())
        selected = AuthoringModeForLegacyPreference(legacyProfile);
    if (selected.empty())
        selected = CanonicalEditorWorkModeId(settings.GetString(SettingKey, {}));
    if (selected.empty())
        selected = "balanced";
    if (!IsValid(selected))
        return explicitMode.empty() ? SetActive("balanced") : false;
    return SetActive(selected);
}

bool EditorWorkModeService::SetActive(const std::string& requestedId)
{
    const std::string id = CanonicalEditorWorkModeId(requestedId);
    const auto it = std::find_if(modes_.begin(), modes_.end(),
        [&id](const EditorWorkMode& mode) { return mode.id == id; });
    if (it == modes_.end())
        return false;
    active_ = static_cast<std::size_t>(std::distance(modes_.begin(), it));
    if (settings_)
    {
        settings_->SetString(SettingKey, id);
        settings_->Flush();
    }
    if (changed_)
        changed_(*it);
    return true;
}

const EditorWorkMode& EditorWorkModeService::Active() const noexcept { return modes_[active_]; }
const std::vector<EditorWorkMode>& EditorWorkModeService::Modes() const noexcept { return modes_; }
bool EditorWorkModeService::IsValid(const std::string& requestedId) const noexcept
{
    const std::string id = CanonicalEditorWorkModeId(requestedId);
    return std::any_of(modes_.begin(), modes_.end(),
        [&id](const EditorWorkMode& mode) { return mode.id == id; });
}
void EditorWorkModeService::SetOnChanged(Changed changed) { changed_ = std::move(changed); }

std::string WorkModePanelDisplayName(const std::string& panelId)
{
    static const std::pair<const char*, const char*> names[] = {
        {kHierarchy, "Hierarchy"}, {kViewport, "Scene"},
        {kInspector, "Inspector"}, {kKit, "Kit"}, {kCodeBox, "Code Box"},
        {kAssets, "Assets"}, {kProblems, "Problems"},
        {kPackages, "Packages"}, {kPerformance, "Performance"},
        {kConsole, "Console"}, {kGpuTimings, "GPU Timings"},
        {kReplay, "Replay Timeline"}, {kLocalSession, "Local Session"},
        {"saga.panel.customize_workspace", "Customize Workspace"}};
    for (const auto& [id, name] : names)
        if (panelId == id) return name;
    return panelId;
}

std::string DescribeWorkModeChange(const EditorWorkMode& from,
                                   const EditorWorkMode& to)
{
    const auto contains = [](const std::vector<std::string>& values,
                             const std::string& value)
    { return std::find(values.begin(), values.end(), value) != values.end(); };
    std::vector<std::string> opened;
    std::vector<std::string> closed;
    for (const auto& panel : to.defaultVisiblePanels)
        if (!contains(from.defaultVisiblePanels, panel))
            opened.push_back(WorkModePanelDisplayName(panel));
    for (const auto& panel : from.defaultVisiblePanels)
        if (!contains(to.defaultVisiblePanels, panel))
            closed.push_back(WorkModePanelDisplayName(panel));
    const std::string name = to.shortName.empty() ? to.displayName : to.shortName;
    std::string text = name + ": ";
    if (!opened.empty() && !closed.empty())
        text += JoinNames(opened) + " opened; " + JoinNames(closed) + " closed.";
    else if (!opened.empty())
        text += JoinNames(opened) + " opened.";
    else if (!closed.empty())
        text += JoinNames(closed) + " closed.";
    else
        text = name + " is on.";
    if (from.codeBoxView != to.codeBoxView &&
        contains(to.defaultVisiblePanels, kCodeBox))
    {
        const std::string view = CodeBoxViewSentence(to.codeBoxView);
        if (!view.empty()) text += " " + view;
    }
    return text;
}
} // namespace SagaEditor
