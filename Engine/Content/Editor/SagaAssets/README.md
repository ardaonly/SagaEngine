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

## Import a 3D model

Open a 3D scene and click **Import 3D** above the viewport. Choose one
local `.glb` or `.obj` file up to 32 MiB to place it at the centre of
the view. For precise placement, drag the file onto a surface or the
ground in the viewport. The marker follows the current snapping settings.
An invalid file or a scene change while loading cancels the import.

You can also choose or drop a local `.zip` or `.rar`. A single eligible
model goes straight into the scene. For several models, search by file
or folder name, select one and click **Import**. Saga reads it in memory.
Other files, including external textures and materials, stay in the archive.
Saga uses the system archive reader (`archiveint.dll` on Windows,
`libarchive.so.13` on Linux). If it is unavailable, extract the model
before importing it. Encrypted archives are unsupported.
Limits are 128 MiB per archive, 512 MiB in declared
contents, 4096 entries, 512 eligible models and 32 MiB per model.

To place another copy, open **Kit → In this project** and double-click
the model under **Models kept in this project**. The card takes its name
from the first named instance, or shows the format and a short ID when
there are no named instances left.

The original stays where it was. The project keeps a converted source at
`Content/Models/<format>.<digest>/model.asset.json`. Identical files share this
source. Dropping changed bytes creates a new model and leaves earlier
objects alone. Undo removes the placed object and keeps its source for
Redo. No link to the original file is needed. The source records a digest,
with unknown credit and unspecified license. Keep the original license
and author information with the project.

Use GLB 2.0 with one static node, one triangle primitive,
baked transforms, normals and an opaque material. A base color texture
must use UV0 and an embedded PNG up to 2048 x 2048. Skins, animations,
morph targets and additional material maps are unsupported.

OBJ imports triangles and convex planar quads as one static mesh with a
plain material. It reads XYZ positions, UV pairs and normals. Export
normals for smooth shading. Missing normals produce flat faces. Triangulate
larger or concave faces before export. MTL files and external textures are
never loaded. Use GLB with an embedded PNG for a textured model.

Both formats allow up to 262,144 output vertices and 524,288 triangles.
UV seams, hard edges and generated flat normals may split vertices.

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
