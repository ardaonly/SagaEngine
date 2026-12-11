// SPDX-License-Identifier: MPL-2.0
/// @file WorkModeWidgets.h
/// @brief Widgets that show the three work modes: icon and the large card
///        used on the home page.

#pragma once

#include "SagaEditor/Authoring/AuthoringMode.h"
#include "SagaEditorQt/EditorIcons.h"

class QPushButton;
class QWidget;

namespace SagaEditor
{

/// The Saga 16 icon of a work mode, by its icon role ("quick", "balanced",
/// "full"). Unknown roles fall back to the Quick icon.
[[nodiscard]] EditorIcon WorkModeIcon(const std::string& iconRole) noexcept;

/// A large checkable card for one mode: a large icon, the name and the
/// highlights. The tagline is its accessible description; the caller
/// shows it for the chosen card, names the card, groups it and connects it.
[[nodiscard]] QPushButton* MakeWorkModeCard(const EditorWorkMode& mode, QWidget* parent);

} // namespace SagaEditor
