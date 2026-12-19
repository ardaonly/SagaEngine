// SPDX-License-Identifier: MPL-2.0
/// @file EditorStyle.h
/// @brief Qt helpers for the Swiss editor style: bundled content, roles, kickers.
///
/// Colors live in the theme (SagaEditor/Themes/BuiltinThemes.h). Widgets
/// never set colors; they set a `role` or `kind` property that the theme's
/// stylesheet styles, so switching themes restyles every widget.

#pragma once

#include "SagaEditorQt/EditorIcons.h"

#include <filesystem>
#include <functional>

#include <QString>

class QAbstractButton;
class QIcon;
class QLabel;
class QWidget;

namespace SagaEditor
{

/// Finds the editor content in <executable dir>/../content/editor: registers
/// its fonts (Inter, JetBrains Mono) with Qt and remembers where the icons
/// and the logo are. Call once after the QApplication exists and before the
/// first theme is applied. Returns false if the folder, a font or the icons
/// are missing; Saga then falls back to the system font and shows no icons.
bool InitializeEditorContent(const std::filesystem::path& executablePath);

/// Points icon and logo lookup at a content folder that holds `icons/` and
/// `brand/` (any letter case). For tests that run from the source tree.
void SetEditorContentRoot(const std::filesystem::path& contentRoot);

/// The Saga Assets folder (`sagaassets/`, any letter case) of the content
/// folder set above. Empty when it was not found.
[[nodiscard]] std::filesystem::path EditorSagaAssetsFolder();

/// Sets the widget's `role` and re-polishes it so the stylesheet applies.
void SetStyleRole(QWidget* widget, const char* role);

/// Sets a button's `kind` ("primary", "accent", "ghost", "chip", "sidebar")
/// and re-polishes it.
void SetButtonKind(QAbstractButton* button, const char* kind);

/// A small upper-case label with wide letter spacing above a card or
/// section ("NEW PROJECT", "RECENT"). Qt stylesheets cannot transform text,
/// so the helper does it.
[[nodiscard]] QLabel* MakeKickerLabel(const QString& text, QWidget* parent);

/// Upper-cases and letter-spaces an existing label as a kicker.
void ApplyKickerStyle(QLabel* label);

/// Gives `apply` an editor icon, now and again whenever the theme changes
/// between light and dark. `watched` is the widget whose palette events
/// trigger the redraw; the binding is its child and goes away with it.
void BindThemedIcon(QWidget* watched, std::function<void(const QIcon&)> apply,
                    EditorIcon icon,
                    EditorIconSurface surface = EditorIconSurface::Theme,
                    EditorIconColor color = EditorIconColor::Category,
                    int pixelSize = 16);

} // namespace SagaEditor
