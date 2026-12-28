# Exporting a game

**File > Export Game…** builds your game into a folder that runs without
Saga, on a computer that has never seen your project. Zip it and send it to a
friend, or keep the folder on a server.

## The export window

The window shows a preview of what will be built. Choose the game name, an
optional launch file name, an output folder and whether to make a ZIP, then
press **Export**. Saga saves the project and the settings and builds in the
background. The output folder defaults to `Saga Exports` in your home folder;
the full path you pick stays out of the project settings, so the project can
move between computers.

The settings are saved in the project's `BuildProfiles.saga.json` and are
shared by everyone who works on the project.

### Release and Development

The **Build profile** on the General tab chooses one of two kinds of build.
Both share the game name, icon, title, studio and version; each keeps its own
console, content and ZIP settings.

| Profile | Example folder | Console | ZIP | Game code |
| --- | --- | --- | --- | --- |
| **Release** | `My game 12` | On demand | On | Optimized C#, compiled to machine code on Windows when it can be |
| **Development** | `My game 12 (Dev)` | Always open | Off | Debug C# with its symbols, and a private .NET runtime |

Use Development for your own testing. Its symbols file holds your source file
names and line numbers, so keep it with the game's DLL when you move the
game; your C# files themselves are never copied. A Development export also
writes `Data/Project/Diagnostics/build.json`, and after a run you will find
`startup-ready-v1.json` and `runtime-result-v1.json` next to it.

### Game identity

On Windows a game called `My game 12` becomes `My game 12.exe` and a `Data`
folder; keep them together. The **Game identity** tab sets the window
title, the studio and the version (three or four numbers, such as `1.0.0`),
which Windows also shows in the file's properties. Choose a square PNG or
ICO, 16 to 4096 pixels, for the icon of the executable and the window. Saga
keeps a 256 pixel copy in the project, so the original picture can move.

On Linux the launcher is `run`, beside `Data`.

### Windows console

| Choice | Normal start | Started with `--console` |
| --- | --- | --- |
| Disabled | Hidden | Hidden |
| On demand | Hidden | Shown |
| Always open | Shown | Shown |

For example, in PowerShell, `& '.\My game 12.exe' --console` shows the
game's messages. Other arguments pass through to the runtime, such as the
[graphics options](../make/graphics.md#settings-for-players).

### Packing the content

**Pack game content into Content.pak**, on by default for Release, stores each
cooked scene, input map, mesh, material and screen description once in
`Data/Project/Content.pak`. Sound banks, clips, screens' resource files and
the game's code stay as separate files. The exporter reads every object back
before it publishes the game, and the runtime checks each object's SHA-256
before it uses it, so a damaged file is found at once. The pack is not
encrypted or signed.

Development leaves the cooked files loose, so you can look at them.

### Checks before you export

**Checks** in the export window looks at the export before it is built. The
checks run in the background when the window opens and again after you change
a setting. They read the saved project and package files; they save nothing
and start no build. Press **Check again** after you fix a file outside the
editor, and point at an item to see the path it is about.

- **Blocked** turns Export off. Look at the project lock, the package
  manifest, the C# bridge, the tools, the runtime and the output folder.
  Choose another folder if this one holds an export of another profile or
  distribution.
- **Warning** still lets you export. Replacing an earlier export also
  replaces any saves and edited server settings inside its folder, so copy
  those elsewhere first. On Windows, missing native compiler tools still allow
  a Release build that carries its own .NET runtime.
- **Passed** covers the checks shown. Free space is measured on the drive you
  export to, and the minimum it asks for covers two copies of the runtime
  while the build runs. Game assets, the build tools and the ZIP need more.

Export runs the checks again before it saves. The build itself still checks
its inputs, compiles the scripts and checks every file it publishes.

### Distribution

**Game Only**, **Game + Server**, **Dedicated Server** and
**Join Server (Client)** decide whether the export carries a server and how
it starts. See [Hosting and joining](../multiplayer/hosting.md).

## The game's code

On Windows a Release export compiles the game's C# ahead of time into one
machine-code library, `Native/GameCode.dll`. The game then ships no .NET
runtime and no readable assemblies, and your code is much harder to read
back. The runtime refuses to start when that library does not match the rest
of the game.

The compiler comes with Saga. Linking also needs the Microsoft C++ build
tools and the Windows SDK, which Saga cannot ship. When they are missing the
export still works, with the .NET runtime beside the game, says so, and
offers to install the Visual Studio C++ Build Tools in one click.

## Trying the exported game

**Export** leaves the game closed. **Export & Run** does the same checks,
publishes the folder, finishes the ZIP if you asked for one and starts the
game's own launcher. If the ZIP is cancelled or cannot be finished, the game
does not start by itself, but the published folder is there to try by hand.

The result page shows the launcher, the profile, how many files there are,
the size and the ZIP. **Open folder** and **Open ZIP location** show the
output, **Run again** starts the same folder again and **Back to settings**
lets you change the options and build again. Each run first checks the
launcher, the runtime and the launch settings against this export, so a
stale or moved launcher asks for a new export.

- **Game + Server** starts the player. Tick the server box to try the
  server's launcher instead. One test runs at a time.
- **Dedicated Server** starts the server on its UDP port. A test never asks
  the router to forward the port.
- **Export & Join** asks for the server's address or join code and a player
  name on the result page; press **Join** to connect. These fields are not
  saved.
- On Windows, a **Game console** set to **On demand** shows a console box
  for the test. On Linux the editor shows the launcher's output itself.

The game counts as running once it reports that it is ready, which the editor
waits up to 90 seconds for. **Stop**, or closing the window, asks the game to
stop and ends it after five seconds if it does not answer.

**Open reports** after a test shows `ready.json`, `result.json` and, when
there is one, `launcher.log`. Each test gets its own `Saga-export-<id>`
folder in the system's temporary folder. The reports can hold paths and the
game's output, so read them before you share them.

## Sharing the ZIP

The optional ZIP sits beside the export folder. Its files are stored without
compression and keep whether they can be run, and it carries a short guide at
`Data/How to play.txt`. Tell players to extract the whole archive before
playing. A ZIP that cannot be written, such as one over 4 GB, leaves the game
folder complete and says why.

When an export fails, its problems are listed in Problems under `export`, and
Saga opens the first C# line, or block, that needs fixing.

## Exporting from the command line

`SagaStandaloneBuild` builds a project with one profile from its
`BuildProfiles.saga.json`, the same way the editor does. From a build of
Saga:

```sh
export SAGA_ENGINE_VERSION="$(tr -d '[:space:]' < VERSION)"
build/RelWithDebInfo-$SAGA_ENGINE_VERSION/bin/SagaStandaloneBuild \
  --project MyGame/MyGame.sagaproj --profile standalone \
  --output MyGame-build \
  --runtime build/RelWithDebInfo-$SAGA_ENGINE_VERSION/bin/SagaRuntime --rid linux-x64
MyGame-build/run
```

| Option | What it does |
| --- | --- |
| `--export-mode Release` or `Development` | Overrides the saved build profile for this run. |
| `--distribution` | `GameOnly`, `GameAndServer`, `DedicatedServer` or `Client`. |
| `--content packed` or `loose` | Overrides content packing for this run. |

Use a separate `--output` folder for each profile and distribution; the
command refuses to replace a build of another kind. Errors go to standard
error and a JSON report to standard output, including the size of the
content and of the whole game folder.

A project with no `BuildProfiles.saga.json` gets a default one the first time
it is exported. The smallest valid file is:

```json
{
  "schemaVersion": 1,
  "profiles": [{ "id": "standalone", "kind": "Standalone" }]
}
```

## Limits

- Builds are for Windows and Linux x64 only.
- Exported games are not signed, so Windows SmartScreen may warn the first
  time a player starts one.
- On Linux the system libraries the runtime needs are not bundled.
- The game writes its logs inside its own folder, so it needs a folder it
  can write to.
