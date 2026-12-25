# Saga Assets

Ready-made characters, props, models and backdrops that the Saga editor
offers in the Kit. Picking one copies only the chosen files, and a note of
where they came from, into the game project.

- `catalog.json` lists every item (schema `saga-assets`, version 1). Each
  item has 2D costumes (PNG), 3D models (GLB with a preview image) or both.
  The first costume and the first model are the defaults. A clip's `steps`
  give a costume index and a frame time in milliseconds.
- `Saga/` holds Saga-original art, licensed under CC-BY-4.0. Credit:
  "Saga Assets by Arda Koyuncu, licensed under CC BY 4.0".
- `Kenney/` and `KayKit/` hold selected files from Kenney's New Platformer
  Pack 1.1 and Kay Lousberg's KayKit Prototype Bits 1.0, under CC0-1.0.
  Their license text is in `LICENSE.txt` and their source in `SOURCE.md`.

Every file's SHA-256 is recorded in `catalog.json`.

## Place a 3D model

Open a 3D scene, choose **Kit → Library**, pick **Characters** (or search
for it) and select a model such as Pearl. Its preview shows beside the
cards, with its source and credit.
Under **Use this model**, keep **Add a new object** and click
**Place Pearl**. The model appears selected at the origin. Move it with
the gizmo and save the scene. Double-click still copies the original
files without adding an object.

To give an object that is already in the scene this look, select the
object first, choose **Replace <name>'s appearance** and click the
button under it. The object keeps its place, size and behaviors; only
its MeshRenderer changes, as one step that Undo takes back.

The first placement saves a source at
`Content/Models/<id>/model.asset.json` and registers it in the project.
Keep both files with the scene. Further placements share that source.
Undo removes the instance and leaves the source available for redo or
another scene. An edited source or an existing unrelated folder blocks
replacement. Keep the attribution from the source with the game.

This path accepts a single static triangle mesh with baked transforms,
normals and one opaque material. A base colour texture needs UVs and an
embedded PNG up to 2048 × 2048. The project stores the decoded RGBA
pixels, geometry and credit together, so it can build without the catalog.
The source can be larger than the GLB. For example, Pearl takes about
7 MB in the project.
