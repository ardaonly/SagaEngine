# 2D and 3D scenes

Every scene is 2D or 3D, and stays that way. A project can hold both kinds,
and a game can walk from one into the other: a side-view meadow leads into a
3D house and back out again.

To use a model and a sprite together in the same scene, enable
[Foldlight](models-and-pictures.md#foldlight).

![Two Worlds: a 2D meadow with a raised platform and a coin](../../assets/editor/two-worlds.png)

## Adding scenes

**+ Scene** above the objects, or **File > New 2D Scene** and
**File > New 3D Scene**, asks for a name and adds a scene. The file goes next
to the project's first scene, named after it (`Level 2` becomes
`Level2.sagascene`), and the project file is saved straight away. A new 3D
scene starts with ground, a sun and a camera; a new 2D scene with a sun and a
flat camera.

The scene picker switches scenes and marks each one "(2D)" or "(3D)" once the
project has both. Play starts in the scene that is open. An exported game
starts in the start scene, which **+ Scene > Set as Start Scene** chooses and
the picker marks "(start)".

## 3D scenes

A 3D scene is seen through a perspective camera. Objects have a position,
a rotation in degrees and a scale, with Y up. Bodies and colliders use 3D
physics (Jolt), and a player walks with a capsule that slides along walls and
climbs small steps.

## 2D scenes

A 2D scene is drawn by an orthographic camera that looks straight at it. The
editor shows it flat from the front: every drag pans and the wheel zooms.
Played games use the same flat camera. Its physics is 2D (Box2D): boxes,
circles, capsules, polygons and edge chains collide, one-way platforms hold
from above only, and triggers sense without blocking. Rays, overlaps,
forces, impulses and torque work through the same script calls as in 3D.

2D scenes are drawn without tone mapping or fog, in the editor and in the
game, so a sprite keeps the exact colors of its picture.

### Joints

A **Joint 2D** component hangs its object on another object, or on a fixed
point in the world when it names no other object. Both objects need a
Collider, and an object can have up to eight joints.

| Joint | What it does | For example |
| --- | --- | --- |
| **Hinge** | Turns around its anchor. | A door, a pendulum, a flipper. |
| **Distance** | Keeps the anchor at a set length from the other end. | A rod, or with a spring a bouncy rope. |
| **Slider** | Moves only along its axis and never turns. | A lift, a piston. |
| **Wheel** | Spins freely on a sprung axis. | A car's wheel. |
| **Weld** | Holds the two objects together. | Parts that break apart later. |

Anchors and the axis are in meters in the object's own space, measured from
its position. A **limit** gives the lowest and highest angle in radians for a
Hinge, and the shortest and longest distance in meters for the others, so a
Distance joint with a limit and no spring is a rope that goes slack. A
**motor** gives a speed and the most force or torque it may use, a **spring**
gives cycles a second and damping, and **Collide connected** lets the two
objects still bump each other. A joint with a **break force** in newtons
breaks when it pulls harder than that and stays broken until the scene starts
again. Joints work only in 2D scenes.

In the scene file a joint is `{"type": "Joint2D", "joint": "Hinge", ...}` with
`anchor`, `connectedEntityId`, `connectedAnchor`, `axis`, `limit`, `motor`,
`spring`, `collideConnected` and `breakForce`.

### Sprites

A **Sprite** shows a picture as a flat, see-through card in a Background,
Middle or Foreground layer, with an order inside the layer, a tint and a
flip. **Import sprite** adds a PNG, or drop the PNG on the scene; a sprite
sheet is cut frame by frame and pixel art stays sharp. The engine ships a white square and a white
circle to start with.

A **Sprite animation** gives a sprite named clips, each with its own speed
and whether it loops. With **Follows movement** on it shows "idle", "run",
"jump" and "fall" as the object moves, and **Face movement** turns the sprite
the way it goes, so a platformer hero animates without a script. A strip of
square frames side by side becomes the sprite's "idle" clip when you import
it. Scripts play their own clips on top: see
[Game logic](../scripting/game-logic.md#sprite-animations).

### The 2D camera

A **Camera 2D** on the scene's camera follows an object. The object moves
freely inside a dead zone first, an offset sets where the camera looks from
it, smoothing eases the camera after it at the same pace on any frame rate,
and bounds keep the view inside the level. With **pixels per meter** set,
pixel art is shown at the closest whole-number zoom and the camera moves by
whole screen pixels, so pixels stay square.

A **Parallax** object moves only part of the way with the camera, the way
far hills and skies do.

### Seen from above

A 2D scene can be a side view, such as a platformer, or a world seen from
above, such as an adventure. For the second:

- A sprite's **Lower is in front** draws sprites lower on the screen over
  those higher up, so a character walks behind a tree and in front of it again.
- A **Gravity 2D** component on any object sets which way and how hard things
  fall, across and up, in meters per second per second. 0, 0 makes nothing
  fall. Without one, things fall down at 9.81.
- An animation **Seen from top down** picks "walk-up", "walk-down" and
  "walk-side" by the way the object walks, and the matching "idle" clips by
  the way it last faced.

The Kit's **Top-Down 2D Player** brings all three: it walks in eight
directions with <kbd>W</kbd> <kbd>A</kbd> <kbd>S</kbd> <kbd>D</kbd> and
<kbd>E</kbd> plays its "attack" clip. The **2D Platformer Player** speeds up
and slows down smoothly, still jumps a moment after it runs off a ledge, and
makes a short hop when <kbd>Space</kbd> is let go early.

## Tiles

A **Tilemap** paints a 2D level from tiles on a grid. Open the **Tiles** tab
of the Kit to pick a tile or a terrain and paint in the scene. Solid tiles
that touch become as few colliders as the grid allows, so a body slides along
a floor or a wall without catching on the seams. A solid tile can be one-way:
a ledge the player jumps up through and lands on. A tile whose material is a
sprite picture is drawn as a sprite, in the tilemap's layer.

### Terrains

A terrain paints its edges and corners by itself. Saga ships three:

| Terrain | Use |
| --- | --- |
| **Grass** | Ground to walk on, seen from above. |
| **Ground** | Solid earth with grass on top, for a side view. |
| **Water** | Solid water. |

When you paint, each cell, and the cells around it, takes the tile whose
sides match its neighbours. Inside corners are rounded off too, so an
L-shaped pond or a step in a cliff gets a clean corner. Each Saga terrain has
47 tiles; they come into your tilemap the first time you need them, in the
same step you can undo.

In the scene file a terrain tile says which of its sides join more of the
same terrain in `"edges"` (1 up, 2 right, 4 down, 8 left, added up), and which
inside corners it rounds off in `"corners"` (1 up-right, 2 right-down,
4 down-left, 8 left-up). A tile set of your own can use the same fields.

## Moving between scenes

A behavior switches scenes with the **go to scene** block or
`World.LoadScene("Level2")`. Shared values such as the score come along;
everything that belongs to an object starts over. A door can also say where
the player arrives, and a **Scene fade** darkens the screen in between. In a
multiplayer game only the server switches, and every player follows.
[Game logic](../scripting/game-logic.md#going-to-another-scene) has the
blocks and the details.

The [Two Worlds](../../../Samples/TwoWorlds/) sample does all of this: collect
a coin in a 2D meadow, walk into a 3D house, and come back out at the door
you went in by, with the coin still collected.
