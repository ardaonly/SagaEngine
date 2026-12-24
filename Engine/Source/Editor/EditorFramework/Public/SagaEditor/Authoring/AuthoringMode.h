// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <functional>
#include <string>
#include <vector>

namespace SagaEditor
{
class IEditorSettingsStore;

/// One dock zone of an official work mode. Panels in a group share one
/// zone as tabs; the first panel is the one in front.
struct WorkModeDockGroup
{
    /// "left", "right", "right_below" (stacked under the right zone),
    /// "bottom" (under the scene) or "bottom_strip" (a thin row under the
    /// bottom zone).
    std::string area;
    std::vector<std::string> panels;
    /// Preferred size in pixels across the zone (width for left/right,
    /// height for right_below and the bottom zones). Zero keeps the backend default.
    int size = 0;
};

/// Canonical placement of an official work mode. No mode shows more than
/// four zones around the scene, so extra panels always become tabs.
struct WorkModeLayout
{
    std::vector<WorkModeDockGroup> groups;
    /// Panels that open in their own window rather than in a zone, because
    /// they are wide tool pages that would squeeze the scene.
    std::vector<std::string> ownWindowPanels;
};

struct EditorWorkMode
{
    std::string id;
    std::string displayName;
    std::vector<std::string> defaultVisiblePanels;
    std::vector<std::string> defaultCommands;
    std::string densityPolicy;
    std::string diagnosticPolicy;
    std::string dockingPolicy;

    // Presentation only. None of these change project truth or behaviour.
    std::string shortName;               ///< "Quick", "Balanced", "Full Control".
    std::string tagline;                 ///< One line for the mode card.
    std::vector<std::string> highlights; ///< "What you'll see" bullets.
    std::string iconRole;                ///< "quick", "balanced" or "full".
    std::string codeBoxView;             ///< "blocks", "split" or "code".
    std::string blockDepth;              ///< "high", "mixed" or "low".
    bool technicalDetails = false;       ///< Show advanced tool buttons.
    std::vector<std::string> toolbarCommands;
    WorkModeLayout layout;
};

class EditorWorkModeService
{
public:
    using Changed = std::function<void(const EditorWorkMode&)>;

    [[nodiscard]] bool Init(IEditorSettingsStore& settings,
                            const std::string& explicitMode = {},
                            const std::string& legacyProfile = {});
    [[nodiscard]] bool SetActive(const std::string& id);
    [[nodiscard]] const EditorWorkMode& Active() const noexcept;
    [[nodiscard]] const std::vector<EditorWorkMode>& Modes() const noexcept;
    [[nodiscard]] bool IsValid(const std::string& id) const noexcept;
    void SetOnChanged(Changed changed);

    static constexpr const char* SettingKey = "Editor/WorkMode/v1";
    static constexpr const char* AppearanceSettingKey = "Editor/Appearance/v1";
    static constexpr const char* ThemeSettingKey = AppearanceSettingKey;
    static constexpr const char* MigrationVersionKey =
        "Editor/PreferenceMigration/version";

private:
    IEditorSettingsStore* settings_ = nullptr;
    std::vector<EditorWorkMode> modes_;
    std::size_t active_ = 0;
    Changed changed_;
};

using AuthoringMode = EditorWorkMode;
using AuthoringModeService = EditorWorkModeService;

/// One-time, idempotent conversion of private legacy preferences.
void MigrateLegacyEditorPreferences(IEditorSettingsStore& settings);
[[nodiscard]] std::string AuthoringModeForLegacyPreference(
    const std::string& value);
[[nodiscard]] std::string CanonicalEditorWorkModeId(const std::string& value);

/// Readable name of a product panel, e.g. "Code Box" for saga.panel.code_box.
[[nodiscard]] std::string WorkModePanelDisplayName(const std::string& panelId);

/// Short sentence shown after a mode switch, e.g.
/// "Balanced: Assets, Code Box and Problems opened."
[[nodiscard]] std::string DescribeWorkModeChange(const EditorWorkMode& from,
                                                 const EditorWorkMode& to);
} // namespace SagaEditor
