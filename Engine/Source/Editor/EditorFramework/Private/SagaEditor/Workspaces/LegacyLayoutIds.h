// SPDX-License-Identifier: MPL-2.0
#pragma once

namespace SagaEditor::LegacyLayout
{
// Persisted IDs used only to read older workspaces and migrate preferences.
// Only the layout that shared Studio's panels supplies initial preferences.
inline constexpr const char* PreferenceSource = "balanced";
inline constexpr const char* Ids[] = {"quick-production", PreferenceSource, "full-control"};
} // namespace SagaEditor::LegacyLayout
