// SPDX-License-Identifier: MPL-2.0
/// @file StudioLayout.h
/// @brief Saga Studio, the editor's one layout: which panels sit where and
///        what the Code Box starts on. Presentation only; nothing here
///        changes a project or how a game behaves.

#pragma once

#include <string>
#include <vector>

namespace SagaEditor
{
class IEditorSettingsStore;

/// One dock zone of Saga Studio. Panels in a group share one zone as tabs;
/// the first panel is the one in front.
struct StudioDockGroup
{
    /// "left", "right", "right_below" (stacked under the right zone) or
    /// "bottom" (under the scene).
    std::string area;
    std::vector<std::string> panels;
    /// Preferred size in pixels across the zone (width for left/right,
    /// height for right_below and bottom). Zero keeps the backend default.
    int size = 0;
};

/// Where Saga Studio puts its panels around the scene.
struct StudioDockLayout
{
    std::vector<StudioDockGroup> groups;
    /// Panels that open in their own window rather than in a zone, because
    /// they are wide tool pages that would squeeze the scene.
    std::vector<std::string> ownWindowPanels;
};

struct StudioLayout
{
    std::string id;                      ///< "studio"; keys the saved dock placement.
    std::string displayName;             ///< "Saga Studio".
    std::vector<std::string> defaultVisiblePanels;
    std::string codeBoxView;             ///< "blocks", "split" or "code".
    std::string blockDepth;              ///< "high", "mixed" or "low".
    /// Engine words, ids and tool pages; the person turns them on in
    /// Customize Editor.
    bool technicalDetails = false;
    std::vector<std::string> toolbarCommands;
    StudioDockLayout docks;
};

/// The one layout the editor opens in.
[[nodiscard]] const StudioLayout& SagaStudioLayout();

/// Setting key of the chosen theme.
inline constexpr const char* AppearanceSettingKey = "Editor/Appearance/v1";
/// Version of the one-time clean-up of older editor settings.
inline constexpr const char* PreferenceMigrationVersionKey =
    "Editor/PreferenceMigration/version";

/// One-time, idempotent clean-up of older editor settings: earlier editors
/// kept a work mode and per-mode preferences; Saga Studio keeps one set.
/// A theme picked from an old persona is carried over.
void MigrateLegacyEditorPreferences(IEditorSettingsStore& settings);

/// Readable name of a product panel, e.g. "Code Box" for saga.panel.code_box.
[[nodiscard]] std::string PanelDisplayName(const std::string& panelId);
} // namespace SagaEditor
