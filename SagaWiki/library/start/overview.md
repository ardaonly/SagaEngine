# What Saga is

Saga is an open-source game engine for co-op and multiplayer games. You build
in 2D or 3D, write behaviors with Visual Blocks or C#, try a server and two
players on one computer, and export the game with its own server. Projects
are plain files on your disk. There is no account, store or revenue share.

![Saga Studio with Sagox on a pier between a lighthouse and a palm tree](../../assets/editor/beacon-bay.png)

## Who it is for

Saga is made for solo developers and small teams who want to make games to
play with friends. You can start with ready-made parts and blocks, read the
C# they write, and change it when the blocks are not enough. The same engine
runs the game in the editor, on a player's computer and on the server.

## What you work with

| Part | What it does |
| --- | --- |
| **Saga Studio** | The editor. Scenes, objects, the Kit, Properties and the Code Box in one window. |
| **The Kit** | Ready-made parts (a coin, a door, a player), whole game templates, Saga Assets and your own saved parts. |
| **Saga Canvas** | Paint pictures in 2D or build models from shapes in 3D, then put them in the scene. |
| **Behaviors** | C# classes on objects. The Code Box shows each one as C#, as Visual Blocks or as a list of values. |
| **Play** | Runs the game in its own window. **Server + 2 Players** starts a server and two player windows. |
| **Saga Check** | Plays the game without a window for a moment and lists what to fix. |
| **Export Game** | Builds a folder you can zip and send. It can carry a server for hosting. |

## How the pieces fit

A behavior is the single place where a game rule lives. Blocks are a view of
that C# file, not a second program: change a block and the C# changes, edit
the C# and the blocks follow. In a multiplayer game the server runs the
rules, each player owns their own character, and fields marked `[Sync]` reach
every player. [Multiplayer games](../multiplayer/multiplayer.md) explains the
model in a few pages.

The editor and the game run in separate processes. Play prepares what you
saved and hands it to `SagaRuntime`, the same program an exported game ships,
so what you test is what your players get.

## Where Saga is today

Saga is in early development and is maintained by one person. The editor and
runtime build for Windows and Linux x64. Project formats can still change
between versions, and there are no macOS, web, mobile or console builds yet.
[Known limitations](../project/known-limitations.md) lists what to expect
before you plan a release.

## Where to go next

- [Your first game](getting-started.md) takes you from the download to a
  changed door in a few minutes.
- [Saga Studio](../make/saga-studio.md) is a tour of the editor.
- [Behaviors in C#](../scripting/behaviors.md) and
  [Visual Blocks](../scripting/visual-blocks.md) cover scripting.
- [Building from source](../engine/building-from-source.md) is for working
  on the engine itself.
