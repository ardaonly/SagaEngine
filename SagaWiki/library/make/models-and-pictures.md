# Models and pictures

Take models and pictures from Saga Assets, bring in your own files, or make
them in [Saga Canvas](canvas.md). [Foldlight](#foldlight) lets you import
both into one scene.

## Foldlight

Turn on **Foldlight** in **Packages**. Use **Import** or drop a local model
or PNG on the scene. The scene keeps its camera and physics. Each object
still has one visual, either a Shape or a Sprite.

- **In 2D**, drop a static model beside a sprite. Choose a mesh in the
  hierarchy and use **Properties > Add to Object > Foldlight**. **Depth**
  offsets the mesh along world Z in meters. With the default camera, try
  `-1` to put a one-meter cube behind a sprite at the same position or
  `1` to bring it in front. This leaves its collider and children in place.
  For a model with several surfaces, set Depth on each mesh or move the
  whole model with its parent transform.
- **In 3D**, drop a PNG or a horizontal strip of square frames. Add
  **Foldlight** to the sprite. With **Upright** on, the picture turns toward
  the camera around world Y. Turn it off to align with the screen, including
  camera tilt and roll. Remove the component to keep a fixed orientation.
  A Character can use a Sprite with its existing collider and Sprite animation.
  For a character with a Shape, put the Sprite on a child or remove the Shape
  first. The character keeps its 3D movement and collision rules.

The component uses scene schema 3. A project selects
`com.saga.foldlight` version `0.0.11` with module `foldlight.scene`.
In a scene file, add `{"type":"Foldlight","depth":-1}` beside
`MeshRenderer` in 2D or `{"type":"Foldlight","upright":true}` beside
`Sprite` in 3D. Remove these components before disabling the package.
Existing objects without Foldlight keep their appearance.

## Saga Assets

Saga ships about 130 characters, props, buildings and backgrounds, each with
a 3D model, 2D pictures or both. They are in the Kit's Library under Models,
Characters and Images.

Choose a card to see its preview, its source and its credit. Under **Use this
model**, **Place** adds it as a new object. **Replace … appearance** gives the
selected object that look instead: the object keeps its place, size and
behaviors, and Undo takes the change back. Double-click a card to copy its
files into the project's `Content/SagaAssets` folder without adding an
object.

Each copied asset brings an `asset.json` with its credit. Saga's own art is
licensed under CC BY 4.0; credit it as "Saga Assets by Arda Koyuncu, licensed
under CC BY 4.0". The Kenney and KayKit pieces are CC0. Keep the credits with
your game.

## Your own 3D models

Open a 3D scene and press **Import 3D** above the viewport to place a `.glb`
or `.obj` file up to 32 MiB at the middle of the view, or drag the file onto a
surface. The placement marker follows the snap settings. A strip under the
viewport shows the progress, and **Cancel** stops it.

- **GLB** keeps the file's scene: the root comes in as one Kit part that you
  can move as a whole or open to select single meshes. Each surface keeps its
  base color, metallic and roughness values and an embedded PNG or JPEG
  texture. Morph targets are not imported.
- **A GLB with a skinned, animated character** comes in as one object that
  plays its animations. The [Animation](../scripting/animation.md) package
  plays them from blocks and C#.
- **OBJ** comes in as one static mesh with a plain material. Export it with
  normals for smooth shading. MTL files and outside textures are not read;
  use a GLB with an embedded texture for a textured model.
- A **ZIP** or **RAR** archive is read in memory. With one model in it, the
  model goes straight into the scene; with several, search for one and
  press **Import**.

When a model is too large, Saga can show a simplified version for you to
review before it places a static copy. The project keeps a converted copy
under `Content/Models`, so the game builds without the original file. To
place another copy, double-click the model under
**Kit > In this project > Models kept in this project**. Saving the root to
My Kit keeps the whole group for other projects.

The exact limits on file size, surfaces and triangles are in the
[Saga Assets guide](../../../Engine/Content/Editor/SagaAssets/README.md#import-a-3d-model).

## Pictures for 2D

In a 2D scene, **Import sprite** adds a PNG up to 4096 pixels per side, or
drop the PNG on the scene. A sprite sheet is cut into frames, and a strip of
square frames becomes the sprite's "idle" clip. Pixel art stays sharp. See
[2D and 3D scenes](scenes-2d-3d.md#sprites).

## Colors and looks

Select an object and change its color in Properties. Shapes show their
material color and are lit by the scene's lights. In
[Saga Canvas](canvas.md) you can recolour single parts of a model, paint
panels on its faces and give a drawing to objects that move.
