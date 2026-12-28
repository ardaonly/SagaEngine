---
title: Scene and entity authoring
status: bounded
owner: SagaWiki
reviewed_against: 0.0.11-post-cutover
---

# Scene and entity authoring

Scene authoring changes project-owned source through semantic operations. Runtime world state is a consumer or instantiated view of that source, not the editor's hidden save format.

## Durable contract

A scene/entity authoring contract should make these facts explicit:

- stable project-relative identity for the scene and referenced assets;
- entity/component identity independent of a particular widget;
- deterministic serialization where the format promises it;
- validation before source mutation;
- clear distinction between authored defaults and runtime state;
- origin and freshness for generated/imported representations.

The current project-tooling schema expects scene identity, `SceneSourceTruth`, entity identity, `EntitySourceTruth`, component metadata, asset references, and optional generated-artifact records marked non-canonical. Generated records carry an expected source hash when freshness matters. `sagaproject scene-entity-validate` reports malformed input, missing identities, duplicate entities, invalid references, and stale generated evidence without silently repairing source.

## Inspector and viewport

Inspectors edit domain properties through authoring commands. Viewports visualize and manipulate a projection of scene state. Neither should bypass transaction, validation, or source ownership merely for interactive convenience.

## 2D and 3D scenes

A scene records whether it is 2D or 3D in its root `dimension` field (`"2D"` or `"3D"`). A scene without the field is 3D, so existing scenes keep working. The field is authoring data: the packager validates it and leaves the runtime scene payload unchanged.

A 2D scene is drawn by an orthographic camera. Its Camera component uses `"projection": "Orthographic"` with `orthographicSize`, the half height of the visible area in meters, instead of `verticalFovDegrees`. Perspective cameras keep the field of view. The runtime builds the matching projection from whichever form the scene carries.

A scene is made 2D or 3D and stays that kind: the editor has no switch that shows a 3D scene flat. **+ Scene** (or **File > New 2D Scene** and **File > New 3D Scene**) adds a scene of either kind, and the bar over the scene says which kind the open one is. While a 2D scene is open the viewport shows the front orthographic view, every mouse drag pans, and the wheel zooms.

### Seen from above

A 2D scene can be a side view, such as a platformer, or a world seen from above, such as an adventure. For the second, a Sprite's "Lower is in front" (`"sortByY": true`) draws the sprites lower on the screen over those higher up, so a character walks behind a tree and in front of it again; its order only breaks ties. A 2D gravity component (`{"type": "Gravity2D", "gravity": [0, 0]}`) on any object of the scene sets which way and how hard things fall there, across and up, in meters a second each second; 0, 0 makes nothing fall. Without one, things fall down at 9.81. The Kit's **Top-Down 2D Player** brings both: it walks in eight directions with W A S D, as fast one way as another, and E plays its "attack" clip.

### Terrain tiles

A tilemap tile can belong to a terrain (`"terrain": "grass"`) and say by its `"edges"` which of its sides join more of it: 1 up, 2 right, 4 down and 8 left, added up. Painting a terrain fits each cell it touches, and the cells around them, with the tile of that terrain whose edges match its neighbors, so edges and corners draw themselves; erasing fits the cells around again. A tile can also say by its `"corners"` which of its inside corners it rounds off: where two joined sides meet but the cell between them, on the diagonal, is not the terrain (1 up-right, 2 right-down, 4 down-left and 8 left-up). That is how an L-shaped pond or a step in a cliff gets a clean corner. A terrain with only some of its tiles takes the closest one, and a corner counts for less than a side. The Tiles tab offers Saga's own terrains, each as one card: **Grass** to walk on, **Ground** (solid earth with grass on top, for a side view) and **Water** (solid). Their sixteen side tiles come into the tilemap the first time one is painted, in the same undoable step. Each has up to fifteen corner versions, 47 tiles in all, and a corner tile comes in only when a cell needs it. Their ids are `grass-<edges>`, or `grass-<edges>-<corners>` with corners, and the packager draws their pictures.

### 2D joints

A 2D joint (`{"type": "Joint2D", ...}`) hangs its object on another object, or on a fixed point in the world when `connectedEntityId` is empty. Both objects need a Collider, and an object may have up to eight joints. `joint` says what it is: a **Hinge** turns around its `anchor` (a door, a pendulum, a flipper), a **Distance** joint keeps the anchor at its length from `connectedAnchor` (a rod or, with a spring, a bouncy rope), a **Slider** moves only along its `axis` and never turns (a lift, a piston), a **Wheel** spins freely on a sprung `axis` (a car's wheel), and a **Weld** holds the two together. Anchors and the axis are in meters in the object's own space, measured from its position, and a world-pinned Distance joint measures its far end from the object too. `limit` gives the lowest and highest angle in radians for a Hinge and the shortest and longest distance in meters for the others, so a Distance joint with a limit and no spring is a rope that goes slack. `motor` gives a speed and the most force or torque it may use, `spring` gives cycles a second and damping, `collideConnected` lets the two objects still bump each other, and a joint with a `breakForce` in newtons breaks when it pulls harder than that, staying broken until the scene starts again. Joints work only in a 2D scene.

## New projects

A new project is 3D or 2D. Home and **File > New Project** offer the two, in place of a choice of starter games. The 3D template (`Samples/EmptyProject`) starts with ground, a sun, a camera and a player start; the 2D template (`Samples/Empty2DProject`) with a 2D scene, a sun, an orthographic camera and a player start. Saga then puts Sagox from Saga Assets in the first scene and saves the project: in 3D its model, two meters behind the player start, and in 2D its default picture as a two-meter sprite standing in the middle. The model or the picture is kept in the project with Saga Assets' license and credit, as when Sagox is placed from the Kit. The Learn page's tutorial still makes its own Starter Arena project, without Sagox.

## Several scenes

A project can hold several scenes, each 2D or 3D on its own. The scene picker above the objects shows which one is open and switches to another. **+ Scene** next to it, or **File > New 2D Scene** and **File > New 3D Scene**, asks for a name and adds a scene: the file goes next to the project's first scene, named after the scene (`Level 2` becomes `Level2.sagascene` with the id `level-2.scene`), and the project file lists it and is saved straight away. A new 3D scene starts with ground, a sun and a camera; a new 2D scene with a sun and an orthographic camera.

Play starts in the scene that is open. An exported game starts in the start scene: the first scene the project file lists. **+ Scene > Set as Start Scene** moves the open scene to the top of that list, and the picker marks it "(start)". Adding a scene changes the project file but not its packages, so the package lock is written again by itself.

When a project has both 2D and 3D scenes, the picker marks each one "(2D)" or "(3D)", and a game can go between them: a door in a side-view level leads into a 3D house and back, and a Scene fade darkens the screen in between.

A running game can go from one scene to another: a behavior calls `World.LoadScene("Level2")`, or uses the "go to scene" block. Play and an exported game both carry every scene of the project, so any of them can be loaded by its file name without the ending or by its id (`level-2.scene`). See [Going to another scene](csharp-and-visual-blocks.md#going-to-another-scene) for what stays and what starts over.

## Imports and generated data

Imported assets and generated scene data must remain traceable to their inputs. Reimport should preserve intentionally authored data or surface conflicts according to the owning contract; silent replacement is not a safe default.

## Evidence limit

Current editor and scene foundations do not establish a complete scene editor, universal interchange support, production undo/redo across every asset type, or a stable public plugin contract. Historical scene design is retained here only where it protects source identity and transaction semantics.

See [Scene, entity, and project-slice contracts](../reference/scene-entity-and-project-slice-contracts.md) for schema, asset references, semantic edits, runtime prerequisites, slices, visibility, and resolver failure rules.
