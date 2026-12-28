# Saga Studio

Saga Studio is the editor window you work in once a project is open. It has
one layout: the Kit on the left, the scene in the middle with the Code Box
under it, and Objects and Properties on the right. You can move, hide and
resize panels; that changes only your own layout and never the project.

![Coin Rush Arena open in Saga Studio](../../assets/editor/coin-rush-arena.png)

## Home

Saga starts on **Home**:

- **Projects** lists your recent projects and makes a new one. A new project
  is **3D** or **2D**, with a name and a folder (`Documents/Saga Projects` by
  default). Any problem with the name or folder shows before you press
  Create.
- **Learn** has the guided games: **Start first game** makes your own copy of
  Starter Arena, and **Create local race** makes a copy of Coin Rush Arena
  for two players on one computer. Both come with a guide in the status bar.
- **Settings** holds the theme (follow the system, light or dark) and shows
  the Saga version.
- **Feedback**, on Home and in the editor, drafts a GitHub issue or a
  feature request and copies only the version and system details you choose.

## The scene

The bar over the scene shows which scene is open and whether it is 2D or 3D.
The scene picker switches scenes, and **+ Scene** adds one (see
[2D and 3D scenes](scenes-2d-3d.md)).

In a 3D scene, hold the right mouse button to look around and use
<kbd>W</kbd> <kbd>A</kbd> <kbd>S</kbd> <kbd>D</kbd> to fly, with <kbd>Q</kbd>
and <kbd>E</kbd> for down and up. Front, Top and Side views are orthographic, and the wheel zooms them. In
a 2D scene every drag pans and the wheel zooms.

| Key | What it does |
| --- | --- |
| <kbd>W</kbd> <kbd>E</kbd> <kbd>R</kbd> | Move, rotate and scale handles on the selected object. |
| <kbd>Ctrl</kbd> while dragging | Snap to the grid. |
| <kbd>Esc</kbd> | Cancel the drag or the placement in progress. |
| <kbd>/</kbd> | Add a part by name, where the scene view looks. With nothing typed it suggests what fits the scene. |
| <kbd>Ctrl</kbd> <kbd>D</kbd> | Duplicate the selection. |
| <kbd>F5</kbd> | Play, and stop. |

Each drag, rename or added part is one step for **Undo**. The camera
preview shows what the game camera sees, with aspect ratio and composition
guides, and you can set the game camera from the viewport.

## Objects

**Objects** lists what is in the scene with Saga's icons, which tell the kind
by color: world parts in blue, scripts in purple, lights in amber, players
and spawn points in green. The list can also be grouped by kind. Right-click to create, duplicate, delete or move an object to
the top level, and drag an object onto another to make it its child. The
**Add** menu has a Cube, a Plane, a Camera and a Light, which come with the
engine and need no files.

## Properties

**Properties** shows the selected object: its position, rotation in degrees
and scale, and its components (Shape, Camera, Light, Collider, Body, Sprite
and the rest). **Add Component** adds one; **New Behavior…** makes a C#
behavior with the name you type, attaches it and opens it in the Code Box. An
object can run several behaviors, each in its own section with its own
**Remove**.

The X, Y and Z fields carry the axis colors. **Technical details** shows the
ids and fields a creator rarely needs.

## The Code Box

The Code Box under the scene shows the behavior of the selected object in
three tabs:

- **C#**: the code, colored the same way as the code under the blocks.
- **Blocks**: the same code as [Visual Blocks](../scripting/visual-blocks.md).
- **Values**: the behavior's settings as number boxes, sliders and
  checkboxes, the quickest way to tune a speed or a distance.

Drag the strip on its top edge to make it taller. **Fill the editor window**
(<kbd>Ctrl</kbd> <kbd>F11</kbd>) covers the scene and the panels;
**Full screen** (<kbd>F11</kbd>) gives it a window of its own. <kbd>Esc</kbd>
puts it back. You can still press Play from a full-screen Code Box.

## Problems and the status bar

**Problems** lists everything that stops Play or Export, and what a running
game left out, each with its file and line. Double-click a problem to open the
C# line, or the block, that needs fixing. The status bar says in one line
why Play could not start, and shows the guide of a Learn project.

A moment after you save, Saga plays the saved game without a window and
puts what it finds in Problems, so most problems show before you press Play.
See [Play and Saga Check](play-and-check.md).

## Saving and recovery

A dot in the window title means there are unsaved changes, and closing asks
whether to save them. Play saves first. If Saga closes before you save, it
offers the changes back the next time you open the project.

Preview builds of Saga show a one-time reminder to back up your projects,
with links to known issues and to Feedback. The preview number is shown on
Home and in the editor.
