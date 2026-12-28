<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="Engine/Content/Editor/Brand/saga-logo-dark.svg">
    <img src="Engine/Content/Editor/Brand/saga-logo-light.svg" width="68" height="68" alt="">
  </picture>
</p>

<h1 align="center">Saga Engine</h1>

<p align="center">
  <strong>An open-source game engine for co-op and multiplayer games.</strong><br>
  Build in 2D or 3D with Visual Blocks and C#. Test two players locally and ship your own server.
</p>

<p align="center">
  <a href="https://github.com/ardaonly/SagaEngine/actions/workflows/product.yml"><img src="https://github.com/ardaonly/SagaEngine/actions/workflows/product.yml/badge.svg?branch=main" alt="Product builds"></a>
  <a href="https://github.com/ardaonly/SagaEngine/actions/workflows/tests.yml"><img src="https://github.com/ardaonly/SagaEngine/actions/workflows/tests.yml/badge.svg?branch=main" alt="Automated tests"></a>
</p>

<p align="center">
  <a href="#try-saga"><strong>Download</strong></a> &nbsp;·&nbsp;
  <a href="#your-first-edit">First edit</a> &nbsp;·&nbsp;
  <a href="#inside-a-multiplayer-game">Multiplayer</a> &nbsp;·&nbsp;
  <a href="#sample-projects">Samples</a> &nbsp;·&nbsp;
  <a href="#sagasandbox">SagaSandbox</a> &nbsp;·&nbsp;
  <a href="https://ardaonly.github.io/SagaEngine/">Documentation</a> &nbsp;·&nbsp;
  <a href="#build-from-source">Build from source</a>
</p>

[![Saga editor showing Sagox on a pier between a lighthouse and a palm tree, with the Library on the left and scene objects on the right](SagaWiki/assets/editor/beacon-bay.png)](SagaWiki/assets/editor/beacon-bay.png)

<p align="center">
  <strong>Beacon Bay</strong> · A showcase scene built with the models in <a href="Engine/Content/Editor/SagaAssets/">Saga Assets</a>.
</p>

## Try Saga

Choose **Editor** to make a game or **SagaSandbox** to run individual engine scenarios.
The downloads below come from the latest successful [Product run on `main`](https://github.com/ardaonly/SagaEngine/actions/workflows/product.yml).

| Platform | Editor and game runtime | Developer tools |
| --- | --- | --- |
| Windows x64 | [Portable ZIP](https://nightly.link/ardaonly/SagaEngine/workflows/product/main/saga-windows.zip) · [Installer](https://nightly.link/ardaonly/SagaEngine/workflows/product/main/saga-windows-installer.zip) | [SagaSandbox for Windows](https://nightly.link/ardaonly/SagaEngine/workflows/product/main/saga-sandbox-windows.zip) |
| Linux x64 | [Editor for Linux](https://nightly.link/ardaonly/SagaEngine/workflows/product/main/saga-linux.zip) | [SagaSandbox for Linux](https://nightly.link/ardaonly/SagaEngine/workflows/product/main/saga-sandbox-linux.zip) |

Extract the download completely, including any inner ZIP or `.tar.gz` archive.
For the portable editor, launch `bin/Saga.exe` on Windows or `./bin/Saga` on Linux.
Keep the folders beside `bin` in place.

> [!NOTE]
> These are early development builds. Project formats, multiplayer and export workflows can change.
> GitHub keeps each run’s artifacts for 14 days. For a specific commit, open **Actions → Product → Artifacts** on that run.
> [Published releases](https://github.com/ardaonly/SagaEngine/releases) · [Known limitations](SagaWiki/library/governance/non-claims.md)

### Who Saga is for

Saga is built for solo developers and small teams making games to play with friends.
The editor can start a server and two player windows on one machine.
Try it with [Coin Rush Arena](#inside-a-multiplayer-game) or start with the single-player door below.
Your projects stay in local files. Saga requires no account or revenue share.

## Your first edit

**Make a door open twice as fast.** [Starter Arena](Samples/StarterArena/) comes with the editor.

1. Choose **Learn → Start first game**. Name your copy and click **Create project**. The **First game guide** in the status bar stays available while you edit.
2. Press <kbd>F5</kbd> to play. Press <kbd>E</kbd> to raise the door, then press it again to close it.
3. Stop play. Set `Speed` to `5.0` in **Values**, or change `2.5f` to `5f` in [DoorController.cs](Samples/StarterArena/Scripts/DoorController.cs). Save the change.
4. Play again. The door travels the same distance in half the time.

The [input map](Samples/StarterArena/Input/Input.saga.json) binds <kbd>E</kbd> to `Interact`.
The script decides what that action does. Try changing the key while keeping the door logic intact.

### Visual Blocks and C#

Build scenes, edit behaviors with Visual Blocks and write C# in the same editor.
For [supported operations](SagaWiki/library/editor/csharp-and-visual-blocks.md), Visual Blocks update the underlying C# file.
You can edit that file directly to add behavior the blocks can't express.

**Bring in a model.** Drop a local `.glb` or `.obj` file up to 32 MiB onto a surface in the 3D viewport.
The placement marker follows the snap settings. Use **Import 3D** to place a model at the center of the view.
[Model formats and limits](Engine/Content/Editor/SagaAssets/README.md#import-a-3d-model)

## Sample projects

<table>
  <tr>
    <td width="50%"><a href="Samples/TwoWorlds/"><img src="SagaWiki/assets/editor/two-worlds.png" alt="Two Worlds meadow in the 2D editor with a raised platform and a coin"></a></td>
    <td width="50%"><a href="Samples/CoinRushArena/"><img src="SagaWiki/assets/editor/coin-rush-arena.png" alt="Coin Rush Arena in the 3D editor with four runners and coins"></a></td>
  </tr>
  <tr>
    <td valign="top"><strong><a href="Samples/TwoWorlds/">Two Worlds</a> · 2D and 3D</strong><br>Collect a coin in the meadow, walk into a 3D house, then return. The coin stays collected.</td>
    <td valign="top"><strong><a href="Samples/CoinRushArena/">Coin Rush Arena</a> · Multiplayer</strong><br>Race up to three other players for 60 seconds. The server awards coins and updates the scoreboard.</td>
  </tr>
</table>

In **Projects**, choose **3D** for models and depth or **2D** for sprites and a flat camera.
In **Learn**, create your own copy of Starter Arena or Coin Rush Arena. Both ship with the editor.
For other samples, open the `.sagaproj` file in the [sample folder](Samples/) of a repository checkout.

| Project | Try this |
| --- | --- |
| [Empty Project](Samples/EmptyProject/) | The 3D template: a ground plane, a light, a camera and a player start. |
| [Empty 2D Project](Samples/Empty2DProject/) | The 2D template: a scene seen flat from the front, with a camera, a light and a player start. |
| [Retro Raid](Samples/RetroRaid/) | Follow a first-person ray shot from the input to a monster hit in C#. |
| [Multiplayer Sandbox](Samples/MultiplayerSandbox/) | Pick up the key in one player window and watch the door open for everyone. |
| [Arena Rush](Samples/ArenaRush/) | Trace how the game combines scripts, assets and packages. |

### Inside a multiplayer game

1. Choose **Learn → Create local race**, name the project and create it. Select **Server + 2 Players** from the arrow beside **Play**, then press **Play**.
2. Press <kbd>Space</kbd> to start the round. Use <kbd>W</kbd> <kbd>A</kbd> <kbd>S</kbd> <kbd>D</kbd> to reach a coin in one window.
3. Watch the score change in both windows. The [server script](Samples/CoinRushArena/Scripts/CoinRushGame.cs) decides who reached the coin.

A player requests a new round through `[Rpc.Server]`. The server owns the clock and scores.
`[Sync]` sends changes to each client and gives late joiners the current values.

~~~csharp
[Sync] public RoundState Round;
[Sync] public float TimeLeft = RoundSeconds;
[Sync] public int RedCoins;
[Sync] public int BlueCoins;
[Sync] public int GreenCoins;
[Sync] public int YellowCoins;
~~~

Follow a player from [movement](Samples/CoinRushArena/Scripts/Runner.cs) to the
[scoreboard](Samples/CoinRushArena/Scripts/CoinRushHud.cs). The
[play guide](Samples/CoinRushArena/README.md) covers solo play, hosting and current limitations.

### Host a game

Export Coin Rush Arena and open the `Server` folder in the exported game.
The start and stop scripts run the server on your machine. Friends can select **Join** and enter the
code shown by the server. The server requests a port mapping through UPnP. If the router refuses,
you may need manual port forwarding. A shared public address can prevent direct connections.

## SagaSandbox

[SagaSandbox](Engine/Source/Programs/SagaSandbox/) is a standalone scenario runner for engine development.
For the playable key-and-door game, open [Multiplayer Sandbox](Samples/MultiplayerSandbox/) in the editor.

Extract `saga-sandbox-windows` or `saga-sandbox-linux` from the [downloads](#try-saga).
Open the extracted `SagaSandbox` folder and run `bin/SagaSandbox.exe` or `./bin/SagaSandbox`.
It opens **Render Playground** by default. Use the commands below from the same folder.

| Scenario | Windows PowerShell | Linux |
| --- | --- | --- |
| List registered scenarios without opening a window | `.\bin\SagaSandbox.exe --list-scenarios` | `./bin/SagaSandbox --list-scenarios` |
| Fly through a scene with WASD and inspect render stats | `.\bin\SagaSandbox.exe render_playground` | `./bin/SagaSandbox render_playground` |
| Scrub recordings and inspect network events | `.\bin\SagaSandbox.exe replay_lab` | `./bin/SagaSandbox replay_lab` |
| Test menus, keyboard focus and text input | `.\bin\SagaSandbox.exe rml_ui` | `./bin/SagaSandbox rml_ui` |

## Current limits

Saga is maintained by one developer. The downloadable builds target Windows and Linux x64.
There are no macOS, web or mobile builds or Steam integration yet.
See [known limitations](SagaWiki/library/governance/non-claims.md) before planning a release.

## Under the hood

The Qt 6 editor and game runtime run in separate processes. Projects keep scenes, scripts and asset
descriptions in local files you can version. The runtime loads the prepared game data.
The engine uses C++20, Diligent Engine for rendering and an entity component system for simulation.

[Architecture](SagaWiki/library/architecture/ownership-and-dependencies.md) ·
[Repository map](SagaWiki/library/start/repository-map.md) ·
[Changelog](CHANGELOG.md) ·
[Test results](https://ardaonly.github.io/SagaEngine/status.html) ·
[Technical debt](SagaWiki/library/governance/technical-debt.md)

## Build from source

Clone the repository with its submodules.

```sh
git clone --recurse-submodules https://github.com/ardaonly/SagaEngine.git
cd SagaEngine
```

### Windows

The primary Windows build uses the following tools.

- Visual Studio 2026 Build Tools with Desktop development with C++
- MSVC v143 14.38 and ATL
- Windows 11 SDK 10.0.26100
- CMake 3.28 or newer
- Ninja
- Python 3 and Conan 2
- sccache
- .NET SDK 10.0.404, the version pinned in [global.json](global.json)

Qt is supplied by Conan.

```powershell
.\scripts\build.ps1
.\scripts\test.ps1 -L suite-quick
```

Run `.\scripts\test.ps1` for the full local test suite.

The first build compiles third-party dependencies and requires
roughly 20 GB of free disk space.

### Linux

Install GCC 14, CMake, Conan 2, Ninja, sccache, Python 3,
the .NET 10 SDK and the development libraries required by
your graphics and window system.

The Linux profile builds with `gcc` and `g++`, so make sure
`gcc --version` reports 14 before you start.

The build needs exactly the .NET SDK named in
[global.json](global.json) (currently 10.0.404). Some
distributions package an older .NET 10 SDK, such as 10.0.1xx,
which the build refuses with "A compatible .NET SDK was not
found". Install the pinned SDK from Microsoft's .NET download
page or with its `dotnet-install` script, and check it with
`dotnet --list-sdks`.

```sh
conan install . --profile:host=Config/conan/profiles/linux-gcc --build=missing
export SAGA_ENGINE_VERSION="$(tr -d '[:space:]' < VERSION)"
cmake --preset linux-gcc
cmake --build --preset linux-gcc --parallel 2
```

<details>
<summary>Repository layout</summary>


| Directory | Contents |
| --- | --- |
| [Engine](Engine/) | Engine source, editor, runtime and managed components. |
| [Samples](Samples/) | Example games and reference implementations. |
| [Tools](Tools/) | Scripting, packaging and development tools. |
| [Tests](Tests/) | Integration, architecture and performance tests. |
| [SagaWiki](SagaWiki/) | Documentation and technical references. |
| [Config](Config/) | Build profiles and repository configuration. |

</details>

## Contributing

Start with the [contributing guide](.github/CONTRIBUTING.md). When reporting a bug, include your
platform, the build or commit, a small project and the steps that reproduce it.

## License

The engine core uses the [Mozilla Public License 2.0](LICENSE).
Saga-owned sample projects use the [MIT License](Samples/LICENSE).

The editor screenshots show [Saga Assets](Engine/Content/Editor/SagaAssets/README.md).
Saga Assets by Arda Koyuncu, licensed under [CC BY 4.0](LICENSES/CC-BY-4.0.txt).
See [Licensing](LICENSING.md) and [Third-party notices](LICENSES/THIRD_PARTY_NOTICES.md)
for the terms covering other bundled content and dependencies.
