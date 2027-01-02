# Known limitations

Saga is in early development and is made by one person. This page lists what
does not work yet, so you can plan around it. When something here changes,
the [changelog](../../../CHANGELOG.md) says so.

## Platforms

- The editor, the runtime and exported games are for **Windows and Linux
  x64**. There are no macOS, web, mobile or console builds.
- Downloads from `main` are development builds, kept by GitHub for 14 days.
- Saga and exported games are not code-signed, so Windows may warn the first
  time they start.
- On Linux the system libraries the runtime needs are not bundled with an
  exported game.

## Projects

- The project format can still change between versions. Saga updates the
  package lock of an older project when it opens it, and says when the format
  itself is too old or too new. Keep projects in Git, or keep a copy, before
  opening them in a much newer Saga.
- There is no stable plugin API. The extension points in
  `EditorExperimental` can change at any time.
- Editing a project from two computers at once is not supported. The editor's
  collaboration layer is local only.

## Models and pictures

- A GLB comes in with its skeletal animations only when it holds a skinned
  character. Other models come in as static meshes. Morph targets, vertex
  colors and animations of plain objects are not imported.
- One model file is at most 32 MiB, and a picture at most 4096 pixels per
  side. The [Saga Assets guide](../../../Engine/Content/Editor/SagaAssets/README.md#import-a-3d-model)
  has the other limits.

## Multiplayer

- Objects created while the game runs are not shared over the network. Place
  what you need in the scene and show, hide or move it.
- There is no password, encryption or account system. Anyone with the
  address or join code can join, so host games for people you know.
- UPnP needs a router that allows it and a public address of your own. Behind
  an address the provider shares, players outside your network cannot join
  without a server elsewhere.
- A server holds up to 64 players. Large worlds with many players are not a
  goal of the current builds.

## Graphics

- GPU tests run on GitHub only on a software driver; real graphics cards are
  tested by hand.
- Saga recommends a quality level from the kind of graphics card. It is a
  starting point, not a measurement of the actual card.

## Technical debt

Work that is known and waiting:

| Area | What is left |
| --- | --- |
| Versions | Changes to the managed API contract require manual updates to the bridge and built-in package descriptors. See [Package compatibility](../engine/releasing.md#package-compatibility). |
| Large files | Some translation units are too large to review comfortably. Their size is recorded in the maintainability baseline, so they cannot grow unnoticed, and they are split one at a time. |
| Tool tests | The full command-line tests of the project tools still read the samples' checked-in build state. They need their own generated fixtures before they can join the `managed-tools` suite. |
| Linux lane | The Nix build lane imports an unpinned `nixpkgs`, so it is not yet reproducible bit for bit. |
| Display tests | The editor's UI tests need an X11 display and run in the Deep checks workflow, not on every push. |

Report a problem with **Feedback** in Saga, or open an issue on GitHub with
your platform, the Saga version (`Saga --version`), a small project and the
steps that show it.
