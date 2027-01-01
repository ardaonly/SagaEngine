# Projects and their files

A Saga project is a folder of text files that you can read, diff and keep in
Git. The editor writes these files; it keeps nothing about your game anywhere
else. Everything the build makes goes into `Build/`, which you can delete at
any time.

## A project folder

| Path | What it holds |
| --- | --- |
| `MyGame.sagaproj` | The project file: its name and id, its scenes, script folders, input maps, screens, sounds and the packages it uses. |
| `Scenes/*.sagascene` | One file per scene: its objects, their components and which behaviors they run. |
| `Scripts/*.cs` | The C# behaviors. Visual Blocks are read from and written to these files. |
| `Input/Input.saga.json` | The input map: named actions and the keys, buttons and sticks that drive them. |
| `Assets/*.asset.json` | Shapes, materials and the models and pictures the project keeps. |
| `Content/` | Copied Saga Assets, imported models, screens (`Content/UI`) and sound banks (`Content/Audio`). |
| `BuildProfiles.saga.json` | Export settings: the build profile, game name, icon, console, distribution and server settings. |
| `SagaPackage.lock` | The exact packages this project was checked against. Commit it. |
| `Build/` | Everything the editor and the exporter produce. Do not commit it. |
| `.saga/` | Your own editor state, such as where the camera was. Not part of the game. |

The 3D and 2D templates come with a `.gitignore` that already leaves out `Build/` and
your personal editor state.

## The project file

The `.sagaproj` lists every file the game is made of, with an id and a
path. The scenes are played and exported in the order they are listed; the
first one is the start scene of an exported game.

```json
{
  "schemaVersion": 0,
  "displayName": "Coin Rush Arena",
  "scenes": [
    { "id": "coin-rush-arena.scene", "kind": "scene", "path": "Scenes/CoinRushArena.sagascene" }
  ],
  "scriptFolders": [
    { "id": "coin-rush-arena.scripts", "kind": "csharp", "path": "Scripts" }
  ],
  "inputMaps": [
    { "id": "coin-rush-arena.input", "kind": "input-map", "path": "Input/Input.saga.json" }
  ],
  "dependencies": [
    { "packageId": "com.saga.gameplay.foundation", "version": "0.0.11", "modules": ["gameplay.highlevel"] },
    { "packageId": "com.saga.net", "version": "0.0.11", "modules": ["net.highlevel"] }
  ]
}
```

The real file has a few more entries, such as `paths` (where generated and
personal state goes) and `engineCompatibility` (the Saga version the project
was made with). You rarely need to edit it by hand: adding a scene, an
input map or a package from the editor updates it and saves it.

## Packages

Packages bring extra C# and blocks into a project, such as the gameplay
helpers or the networking helpers above. Saga's own packages ship with the
engine under `Engine/Distribution/Packages`. A package is split into
modules; a project turns on only the modules it lists, and blocks and C#
types from modules that are off stay out of the palette and out of
autocomplete.

The **Packages** panel lists what the project uses and lets you turn a
module on or off. When the list changes, Saga writes `SagaPackage.lock` again
by itself.

Some of Saga's packages build on others, the way one library builds on
another. A package lists them under `dependencies` in its `package.json`:

```json
"dependencies": [
  { "packageId": "com.saga.math", "modules": ["math.lowlevel"] }
]
```

Adding such a package brings the ones it builds on, with at least those
modules, so your scripts can use them too. The project file keeps only what
you added. `SagaPackage.lock` lists everything, and a package that came in
this way has `requiredBy` with the packages that brought it. In Packages its
page says which package it came with, and it leaves once nothing needs it.
Two packages may not build on each other.

## What Saga generates

Play and Export read the files you saved, never the editor's memory. They
check the project, compile the C#, prepare ("cook") the scenes, input maps,
meshes and screens, and write the results under `Build/`. The runtime only
ever reads these prepared files. That is why Play saves first, and why a
problem in a file shows up in **Problems** with its file and line.

When a file in `Build/` looks wrong, close Saga and delete `Build/`. The next
Play makes it again from your files.

## Opening older projects

Opening a project made with an earlier Saga updates its package lock for the
running version. When the project format itself is too old or too new, Saga
says which version it needs before it changes anything. Keep the project in
Git, or make a copy, before you open it in a much newer Saga.

## Recovery

If Saga closes before you save, it offers your unsaved changes back the next
time you open the project. Recovery copies are kept for scenes, scripts,
input maps and project settings. If Saga or a game you played crashes, it
saves a crash report and tells you about it the next time it starts.
