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

The editor's **2D** toolbar button and **View > 2D Scene** switch the open scene in one undoable step. Going to 2D turns each camera orthographic with a size of 5, faces it straight down the scene's -Z axis, and moves it back to at least z = 10. Going back to 3D restores a 60 degree perspective camera. While a 2D scene is open the viewport shows the front orthographic view, every mouse drag pans, and the wheel zooms.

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
