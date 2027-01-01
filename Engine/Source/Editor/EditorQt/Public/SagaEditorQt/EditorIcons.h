// SPDX-License-Identifier: MPL-2.0
/// @file EditorIcons.h
/// @brief The "Saga 16" editor icons and the Saga logo.
///
/// The icons are filled two-tone vectors on a 16 px grid, stored as SVG in
/// content/editor/icons (source: Engine/Content/Editor/Icons). Saga draws
/// them itself because the Qt build has no SVG module: the files use only
/// filled paths (M L H V C S A Z, absolute coordinates).

#pragma once

#include <QIcon>
#include <QImage>
#include <QPainterPath>
#include <QPixmap>

#include <string>

namespace SagaEditor
{

enum class EditorIcon
{
    // Tools: one color, for toolbars, menus and command buttons.
    Add,
    Close,
    Collapse,
    Delete,
    Duplicate,
    ExitFullScreen,
    Expand,
    Export,
    FullScreen,
    Hidden,
    Import,
    Learn,
    Lock,
    Move,
    OpenFolder,
    Pause,
    Play,
    Redo,
    Rotate,
    Save,
    Scale,
    ScriptDelete,
    ScriptNew,
    Search,
    Select,
    Settings,
    SnapGrid,
    Stop,
    Undo,
    Visible,

    // Objects: colored by category, for the hierarchy, asset lists and
    // inspector headers.
    Animation,
    BlockBehavior,
    Camera,
    Character,
    Client,
    Event,
    Folder,
    Hinge,
    Light,
    Material,
    Model,
    Package,
    PackagePhysics,
    Part,
    Particles,
    PhysicsBody,
    Player,
    PlayerTemplate,
    ScriptCSharp,
    Server,
    ServerStorage,
    Sound,
    SpawnPoint,
    SpotLight,
    Terrain,
    Text,
    Tilemap,
    /// The places objects live in: the world, server storage and the
    /// player template.
    World,
    TriggerArea,
    UserInterface,

    // Status: problems and notifications.
    Error,
    Info,
    Success,
    Warning,
};

/// What the icon is drawn on. Icons have a light-surface and a dark-surface
/// variant; most follow the current theme.
enum class EditorIconSurface
{
    Theme,    ///< the window background of the current theme
    Inverse,  ///< the opposite: a primary button (dark in the light theme)
    Dark,     ///< always dark, such as the home sidebar
};

/// Object icons can be drawn in their category color or in one color, for
/// a toolbar or menu that shows an object.
enum class EditorIconColor
{
    Category,
    Mono,
};

/// The file name (without .svg) of an icon, for tests and diagnostics.
[[nodiscard]] const char* EditorIconName(EditorIcon icon) noexcept;

/// A square icon, sharp at 1x and 2x. Empty when the icon files were not
/// found (see InitializeEditorContent in EditorStyle.h).
[[nodiscard]] QIcon MakeEditorIcon(EditorIcon icon,
                                   EditorIconSurface surface = EditorIconSurface::Theme,
                                   EditorIconColor color = EditorIconColor::Category,
                                   int pixelSize = 16);

/// The Saga logo ("interlocking cat") for a light or dark surface. Null
/// when the logo files were not found.
[[nodiscard]] QPixmap MakeSagaLogo(bool onDarkSurface, int pixelSize, qreal devicePixelRatio = 2.0);

/// The picture a built-in package shows on its card in the Packages panel:
/// pixel art of the package at work, PackageArt/<packageId>.png, or
/// <packageId>.dark.png on a dark surface. Its pixels are meant to be drawn
/// big, so scale it without smoothing. Null when the package has none.
[[nodiscard]] QImage EditorPackageArt(const std::string& packageId, bool onDarkSurface);

/// True when the current application palette is a dark theme.
[[nodiscard]] bool IsDarkTheme();

/// An SVG path's d attribute as a painter path, in the SVG's own units.
/// Empty when the data cannot be read.
[[nodiscard]] QPainterPath ParseSvgPathData(const QString& data);

} // namespace SagaEditor
