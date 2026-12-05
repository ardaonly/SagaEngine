// SPDX-License-Identifier: MPL-2.0
/// @file EditorStyle.h
/// @brief Qt helpers for the Swiss editor style: bundled fonts, roles, kickers.
///
/// Colors live in the theme (SagaEditor/Themes/BuiltinThemes.h). Widgets
/// never set colors; they set a `role` or `kind` property that the theme's
/// stylesheet styles, so switching themes restyles every widget.

#pragma once

#include "SagaEditorQt/EditorIcons.h"

#include <filesystem>
#include <functional>

#include <QPalette>
#include <QString>

class QAbstractButton;
class QIcon;
class QLabel;
class QWidget;

namespace SagaEditor
{

/// Registers the fonts in <executable dir>/../content/editor/fonts (Inter,
/// JetBrains Mono, the Lucide icon font) with Qt. Call once after the
/// QApplication exists and before the first theme is applied. Returns false
/// if the folder or a font could not be loaded; Saga then falls back to the
/// system font and icons show as blank squares.
bool LoadBundledEditorFonts(const std::filesystem::path& executablePath);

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

/// Gives `apply` a line icon drawn in the palette color `role`, now and again
/// whenever the application palette changes (a theme switch). `watched` is
/// the widget whose palette events trigger the redraw; the binding is its
/// child and goes away with it.
void BindThemedIcon(QWidget* watched, std::function<void(const QIcon&)> apply,
                    EditorIcon icon, QPalette::ColorRole role = QPalette::ButtonText,
                    int pixelSize = 16);

} // namespace SagaEditor
