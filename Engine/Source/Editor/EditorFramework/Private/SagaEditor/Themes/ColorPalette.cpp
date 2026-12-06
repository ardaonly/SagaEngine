// SPDX-License-Identifier: MPL-2.0
/// @file ColorPalette.cpp
/// @brief The Swiss light and dark palettes.

#include "SagaEditor/Themes/ColorPalette.h"

#include <cstdio>

namespace SagaEditor
{
namespace
{
constexpr Color Rgb(uint32_t rgb) noexcept
{
    return Color{static_cast<uint8_t>((rgb >> 16) & 0xff),
                 static_cast<uint8_t>((rgb >> 8) & 0xff),
                 static_cast<uint8_t>(rgb & 0xff), 255};
}
} // namespace

std::string ToHex(Color color)
{
    char buffer[10];
    if (color.a == 255)
        std::snprintf(buffer, sizeof(buffer), "#%02x%02x%02x", color.r, color.g, color.b);
    else
        std::snprintf(buffer, sizeof(buffer), "#%02x%02x%02x%02x",
                      color.a, color.r, color.g, color.b);
    return buffer;
}

ColorPalette MakeSwissLightPalette()
{
    ColorPalette p;
    p.background         = Rgb(0xf4f4f2);
    p.surface            = Rgb(0xffffff);
    p.line               = Rgb(0xdcdcd8);
    p.lineStrong         = Rgb(0xb9b9b3);
    p.text               = Rgb(0x18181b);
    p.muted              = Rgb(0x6b6b70);
    p.faint              = Rgb(0x9a9a9f);
    p.onText             = Rgb(0xffffff);
    p.accent             = Rgb(0x1f5eff);  // Saga blue, the one accent
    p.accentSoft         = Rgb(0xe8eefc);
    p.onAccent           = Rgb(0xffffff);
    p.sidebar            = Rgb(0x16161a);
    p.sidebarText        = Rgb(0xc9c9cf);
    p.sidebarActive      = Rgb(0x26262c);
    p.warnForeground     = Rgb(0xa15c00);
    p.warnBackground     = Rgb(0xfff3d6);
    p.danger             = Rgb(0xb42318);
    p.viewportBackground = Rgb(0x2a2a2e);
    p.gizmoAxisX         = Rgb(0xd8483a);
    p.gizmoAxisY         = Rgb(0x4f9a3a);
    p.gizmoAxisZ         = Rgb(0x2350d8);
    p.gizmoSelected      = Rgb(0xe0a526);
    return p;
}

ColorPalette MakeSwissDarkPalette()
{
    ColorPalette p;
    p.background         = Rgb(0x111113);
    p.surface            = Rgb(0x1a1a1d);
    p.line               = Rgb(0x2c2c30);
    p.lineStrong         = Rgb(0x3d3d42);
    p.text               = Rgb(0xececee);
    p.muted              = Rgb(0x9a9aa1);
    p.faint              = Rgb(0x6b6b72);
    p.onText             = Rgb(0x111113);
    p.accent             = Rgb(0x1f5eff);
    p.accentSoft         = Rgb(0x1d2747);
    p.onAccent           = Rgb(0xffffff);
    p.sidebar            = Rgb(0x0b0b0d);
    p.sidebarText        = Rgb(0xc9c9cf);
    p.sidebarActive      = Rgb(0x1f1f24);
    p.warnForeground     = Rgb(0xf0b45a);
    p.warnBackground     = Rgb(0x2e2412);
    p.danger             = Rgb(0xff6b5e);
    p.viewportBackground = Rgb(0x2a2a2e);
    p.gizmoAxisX         = Rgb(0xff6b5e);
    p.gizmoAxisY         = Rgb(0x7cc46a);
    p.gizmoAxisZ         = Rgb(0x5b82ff);
    p.gizmoSelected      = Rgb(0xf0b45a);
    return p;
}

} // namespace SagaEditor
