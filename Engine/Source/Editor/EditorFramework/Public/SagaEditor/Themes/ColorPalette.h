// SPDX-License-Identifier: MPL-2.0
/// @file ColorPalette.h
/// @brief Named color tokens used by EditorTheme — the single source of color truth.

#pragma once

#include <cstdint>
#include <string>

namespace SagaEditor
{

// ─── Color Structure ──────────────────────────────────────────────────────────

/// Simple RGBA color representation.
struct Color
{
    uint8_t r = 0;     ///< Red channel (0-255).
    uint8_t g = 0;     ///< Green channel (0-255).
    uint8_t b = 0;     ///< Blue channel (0-255).
    uint8_t a = 255;   ///< Alpha channel (0-255, 255=opaque).
};

/// "#rrggbb" for an opaque color, "#aarrggbb" (Qt's order) otherwise.
[[nodiscard]] std::string ToHex(Color color);

// ─── Color Palette ────────────────────────────────────────────────────────────

/// The editor's color tokens. Saga's look is flat: square corners, no
/// shadows or gradients, 1 px neutral lines, one blue accent. About 90% of
/// the screen is neutral gray, so the few colored marks stand out.
///
/// UI code refers to these tokens; a theme supplies the values.
struct ColorPalette
{
    // Neutral surfaces and lines
    Color background;      ///< Application background (not pure white).
    Color surface;         ///< Cards, panels and input fields.
    Color line;            ///< Thin separators and card borders.
    Color lineStrong;      ///< Borders of clickable things (buttons, inputs).

    // Text
    Color text;            ///< Body text; also the primary button's fill.
    Color muted;           ///< Secondary text, descriptions, kicker labels.
    Color faint;           ///< Hints and disabled items.
    Color onText;          ///< Text drawn on a `text`-filled primary button.

    // The single accent: selection, focus, the main call to action, links.
    Color accent;
    Color accentSoft;      ///< Background of a selected row or item.
    Color onAccent;        ///< Text drawn on an accent fill.

    // Dark sidebar (dark in both themes)
    Color sidebar;
    Color sidebarText;
    Color sidebarActive;   ///< Selected or hovered sidebar item.

    // Status: one warning color, one danger color.
    Color warnForeground;
    Color warnBackground;
    Color danger;

    // Viewport surroundings stay neutral in every theme.
    Color viewportBackground;

    // Viewport gizmos
    Color gizmoAxisX;
    Color gizmoAxisY;
    Color gizmoAxisZ;
    Color gizmoSelected;
};

// ─── Built-in Palettes ────────────────────────────────────────────────────────

ColorPalette MakeSwissLightPalette();
ColorPalette MakeSwissDarkPalette();

} // namespace SagaEditor
