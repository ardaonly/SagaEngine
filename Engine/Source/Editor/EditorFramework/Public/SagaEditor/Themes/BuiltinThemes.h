// SPDX-License-Identifier: MPL-2.0
/// @file BuiltinThemes.h
/// @brief Saga's built-in Swiss themes and the stylesheet they share.

#pragma once

#include "SagaEditor/Themes/EditorTheme.h"

#include <string>

namespace SagaEditor
{

inline constexpr const char* kSwissLightThemeName = "SwissLight";
inline constexpr const char* kSwissDarkThemeName = "SwissDark";
/// Not a theme of its own: follow the operating system's light/dark setting.
inline constexpr const char* kSystemThemeName = "System";
/// Saga follows the system by default (arda, 2026-12-05).
inline constexpr const char* kDefaultThemeName = kSystemThemeName;

enum class SystemColorScheme
{
    Unknown,
    Light,
    Dark,
};

/// The built-in theme for the system's color scheme. An unknown scheme
/// (an older Windows, a headless session) falls back to the light theme.
[[nodiscard]] const char* ThemeForSystemColorScheme(SystemColorScheme scheme) noexcept;

/// Maps a stored theme name onto a built-in one. Names of the retired
/// themes map to the Swiss theme of the same brightness ("Light" →
/// SwissLight; "Dark", "Midnight", "Nord", "SolarizedDark" → SwissDark).
/// "System" in any letter case becomes kSystemThemeName. Any other name,
/// such as an extension theme, is returned unchanged.
[[nodiscard]] std::string CanonicalThemeName(const std::string& name);

/// The stylesheet for a palette. It styles widgets by type and by two
/// dynamic properties, so code never hard-codes a color:
///
/// - QPushButton `kind`: "primary" (one per screen), "accent" (rare main call
///   to action), "ghost" (toolbars, inline actions), "chip" (checkable
///   option), "sidebar" (item in the dark sidebar); none = normal button.
/// - QLabel `role`: "kicker", "pageTitle", "sectionTitle", "muted", "faint",
///   "danger", "sidebarBrand", "sidebarMuted", "onDark", "onDarkMuted".
/// - QFrame / QWidget `role`: "card" (white, 1 px line), "clickableCard",
///   "sidebar" (dark menu), "callout" (dark block), "separator", "page".
///
/// Qt stylesheets cannot upper-case text or set letter spacing; kicker
/// labels get both from the widget helpers in SagaEditorQt.
[[nodiscard]] std::string BuildSwissStyleSheet(const ColorPalette& palette);

/// A stylesheet with every px text size scaled to textScalePercent and
/// every px padding set for density: "compact" (tighter), "comfortable"
/// (roomier); anything else keeps the theme's own spacing. Colors and
/// geometry rules are untouched, so the theme stays recognisably Saga.
[[nodiscard]] std::string ScaleStyleSheet(const std::string& stylesheet,
                                          int textScalePercent,
                                          const std::string& density);

[[nodiscard]] EditorTheme MakeSwissLightTheme();
[[nodiscard]] EditorTheme MakeSwissDarkTheme();

} // namespace SagaEditor
