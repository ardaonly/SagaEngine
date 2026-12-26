// SPDX-License-Identifier: MPL-2.0
/// @file StudioLayout.cpp
/// @brief Saga Studio's layout and the clean-up of older editor settings.

#include "SagaEditor/Shell/StudioLayout.h"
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

StudioLayout MakeSagaStudioLayout()
{
    StudioLayout studio;
    studio.id = "studio";
    studio.displayName = "Saga Studio";
    // The scene has the room until a behavior is opened: the Code Box is a
    // drawer under it that opens on a behavior's Edit or the toolbar button.
    studio.defaultVisiblePanels = {kHierarchy, kKit, kViewport, kInspector};
    studio.codeBoxView = "blocks";
    studio.blockDepth = "high";
    studio.technicalDetails = false;
    studio.toolbarCommands = {"saga.command.world.play", "saga.command.world.stop",
                              "saga.command.file.save", "saga.command.edit.undo",
                              "saga.command.edit.redo", "saga.command.view.code_box"};
    // The Kit is always open on the left; the objects and their properties
    // are stacked on the right; the code, its problems and the project's
    // files sit under the scene. Console and GPU Timings join the bottom
    // zone once technical details are on. Both sides are as wide, the
    // properties get about three fifths of the right column and the code
    // about two fifths of the middle, so the scene stays the largest part.
    studio.docks.groups = {
        {"left", {kKit}, 300},
        {"right", {kHierarchy}, 300},
        {"right_below", {kInspector}, 560},
        {"bottom", {kCodeBox, kProblems, kAssets, kLocalSession, kConsole,
                    kGpuTimings, kReplay}, 380}};
    studio.docks.ownWindowPanels = {kPackages, kPerformance};
    return studio;
}

// Older editors kept a set of preferences for each of their work modes.
// Saga Studio was carried by the one called "balanced", so its choices
// become the person's own.
constexpr const char* kLegacyStudioPreferences = "Editor/Preferences/Mode/balanced/";
constexpr const char* kLegacyModes[] = {"quick-production", "balanced", "full-control"};
constexpr const char* kPreferenceNames[] = {
    "CodeBoxView", "BlockDepth", "TechnicalDetails", "Toolbar", "NetworkCost"};
constexpr const char* kMissing = "\x1f" "saga-missing-preference" "\x1f";
} // namespace

const StudioLayout& SagaStudioLayout()
{
    static const StudioLayout studio = MakeSagaStudioLayout();
    return studio;
}

void MigrateLegacyEditorPreferences(IEditorSettingsStore& settings)
{
    if (settings.GetString(PreferenceMigrationVersionKey, {}) == "4")
        return;
    if (settings.GetString(AppearanceSettingKey, {}).empty())
    {
        const std::string theme = ThemeForLegacyPersona(
            settings.GetString("persona.activeId", {}));
        if (!theme.empty())
            settings.SetString(AppearanceSettingKey, theme);
    }
    for (const char* name : kPreferenceNames)
    {
        const std::string current = std::string("Editor/Preferences/") + name + "/v1";
        const std::string legacy = settings.GetString(
            std::string(kLegacyStudioPreferences) + name, kMissing);
        if (legacy != kMissing && settings.GetString(current, kMissing) == kMissing)
            settings.SetString(current, legacy);
        for (const char* mode : kLegacyModes)
            settings.Remove(std::string("Editor/Preferences/Mode/") + mode + "/" + name);
    }
    for (const char* mode : kLegacyModes)
        settings.Remove(std::string("Editor/WorkModeLayout/") + mode + "/version");
    // Workspace/layout bytes are deliberately retained here. Their opaque
    // state belongs to UserWorkspaceService's independently versioned,
    // verified migration.
    for (const char* key : {"profile.activeId", "persona.activeId", "initialProfileId",
             "Editor/AuthoringMode/v1", "Editor/WorkMode/v1"})
        settings.Remove(key);
    settings.SetString(PreferenceMigrationVersionKey, "4");
    settings.Flush();
}

std::string PanelDisplayName(const std::string& panelId)
{
    static const std::pair<const char*, const char*> names[] = {
        {kHierarchy, "Objects"}, {kViewport, "Scene"},
        {kInspector, "Properties"}, {kKit, "Kit"}, {kCodeBox, "Code Box"},
        {kAssets, "Assets"}, {kProblems, "Problems"},
        {kPackages, "Packages"}, {kPerformance, "Performance"},
        {kConsole, "Console"}, {kGpuTimings, "GPU Timings"},
        {kReplay, "Replay Timeline"}, {kLocalSession, "Local Session"},
        {"saga.panel.customize_workspace", "Customize Workspace"}};
    for (const auto& [id, name] : names)
        if (panelId == id) return name;
    return panelId;
}
} // namespace SagaEditor
