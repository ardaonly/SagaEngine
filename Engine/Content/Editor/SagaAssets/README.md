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
- `Saga/Sounds/` holds Saga's own short sounds, a tune that loops, and
  `saga.bank.json`, which names them `saga.coin`, `saga.jump`, `saga.music`
  and so on. They are not in
  `catalog.json`: the editor copies the whole folder into a project's
  `Content/Audio/Saga` when a Kit part or a block plays one of them.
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

A strip below the viewport shows the file name and the current operation.
The bar moves while the duration is unknown. During surface conversion the
counter shows completed surfaces out of the total, counting shared surfaces
once. **Cancel** stops placement, even if the reader is still finishing a
mesh. After placement, **Preparing viewport** means the editor is updating
the preview. If this fails, the model stays in the scene. Hover over an
error to read the full message and use **Close** to dismiss it.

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

The selected scene comes in as a single Kit part. Move its root to move
the whole model, or expand it to select individual meshes. A mesh with
multiple primitives has one child per surface, named after its material
when available. Local transforms stay relative to their parents. The
default scene is used, or the first scene if no default is specified.
Files without scenes use all parentless nodes.

Each unique GLB mesh primitive has its own converted source and project
card. The same mesh used on several nodes only needs one set of sources.
To reuse the whole group, save the root to My Kit. Undo and Redo affect
the complete placement together.

Use a self-contained GLB 2.0 up to 32 MiB with triangle primitives
and normals. Each surface can have its own opaque, single-sided base color,
metallic and roughness values and an embedded PNG on UV0 (up to 2048 x
2048). A skinned character keeps its joints and animations. Morph targets,
shear, vertex colors and extra material maps are unsupported. If a surface fails to load, the whole drop
is cancelled.

One drop supports up to 256 unique surfaces, 512 placed objects including
the root and 64 node levels. Per surface the limits are 262,144 vertices
and 524,288 triangles. The combined limits are 1,048,576 vertices,
2,097,152 triangles, 32 MiB of PNG data and 128 MiB of converted sources.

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
