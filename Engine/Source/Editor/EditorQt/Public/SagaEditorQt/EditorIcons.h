// SPDX-License-Identifier: MPL-2.0
/// @file EditorIcons.h
/// @brief The editor's line icons, drawn from the bundled Lucide icon font.

#pragma once

#include <QColor>
#include <QFont>
#include <QIcon>
#include <QString>

namespace SagaEditor
{

/// Each value is the icon's code point in Lucide 1.88.0
/// (Engine/Content/Editor/Fonts/Lucide). Code points change between Lucide
/// releases: update this table together with the font.
enum class EditorIcon : char16_t
{
    ArrowLeft = 0xE048,
    BookOpen = 0xE05F,
    Box = 0xE061,
    Blocks = 0xE4FA,
    Check = 0xE06C,
    ChevronRight = 0xE06F,
    CircleAlert = 0xE077,
    CircleHelp = 0xE082,
    Clock = 0xE087,
    Code = 0xE093,
    Copy = 0xE09E,
    ExternalLink = 0xE0B9,
    Eye = 0xE0BA,
    File = 0xE0C0,
    FilePlus = 0xE0C9,
    Folder = 0xE0D7,
    FolderOpen = 0xE247,
    FolderPlus = 0xE0D9,
    Gamepad = 0xE0DF,
    GraduationCap = 0xE234,
    Hammer = 0xE0EC,
    History = 0xE1F5,
    House = 0xE0F5,
    Info = 0xE0F9,
    Layers = 0xE529,
    LayoutGrid = 0xE0FF,
    Library = 0xE100,
    ListTree = 0xE408,
    Moon = 0xE11E,
    Move = 0xE121,
    Package = 0xE129,
    PanelLeft = 0xE12A,
    Pause = 0xE12E,
    Play = 0xE13C,
    Plus = 0xE13D,
    Redo = 0xE2A0,
    Rotate3d = 0xE2EA,
    Save = 0xE14D,
    Scale3d = 0xE2EB,
    Search = 0xE151,
    Settings = 0xE154,
    SlidersHorizontal = 0xE29A,
    Sparkles = 0xE412,
    Square = 0xE167,
    Sun = 0xE178,
    Terminal = 0xE181,
    Trash = 0xE18E,
    TriangleAlert = 0xE193,
    Undo = 0xE2A1,
    Wrench = 0xE1B1,
    X = 0xE1B2,
};

/// The icon as a one-character string in the icon font.
[[nodiscard]] QString EditorIconGlyph(EditorIcon icon);

/// The icon font at a pixel size. Falls back to the default font (which
/// shows nothing useful) when the bundled icon font was not loaded.
[[nodiscard]] QFont EditorIconFont(int pixelSize);

/// A square icon of `pixelSize` drawn in one color. Line icons are 16 px
/// (20 px in large places) and take their color from the text roles:
/// muted for idle, text for hover/active, accent only for the selection.
[[nodiscard]] QIcon MakeEditorIcon(EditorIcon icon, const QColor& color, int pixelSize = 16);

} // namespace SagaEditor
