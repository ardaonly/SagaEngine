# SagaEngine

**From your first block to your own server.**

Saga is an open-source game engine for building multiplayer games
with Visual Blocks and C#.

Our vision is to give creators the freedom to start small, build
their own systems, distribute standalone games and run their own
servers. All within the same project.

[Download](#try-saga) ·
[Documentation](https://ardaonly.github.io/SagaEngine/) ·
[Samples](Samples/) ·
[Build from source](#build-from-source) ·
[Contributing](#contributing)

> [!NOTE]
> Saga is in early development. Expect breaking changes, incomplete
> workflows and experimental features. Multiplayer, standalone
> distribution and self-hosting are still evolving.

## Why Saga?

Making a game should be easy to start and rewarding to master.

You might begin by placing objects in a scene, connecting blocks
and pressing Play. Later, you might want to write custom movement,
design a competitive multiplayer game or build an entirely new
gameplay system.

You should be able to do all of that without starting over.

That's the idea behind Saga.

## One project, three ways to work

Saga adapts its workspace to the way you want to create.

| Work mode | Experience |
| --- | --- |
| **Quick** | Build scenes with ready-made objects, visual blocks and a focused set of tools. |
| **Balanced** | Work with Visual Blocks and C# side by side. |
| **Full Control** | Work directly in C# with advanced tools, diagnostics and project settings. |

Switch between work modes as your needs change.
Your scenes, scripts and project files stay with you.

## Visual Blocks, real C#

Visual Blocks are built directly on top of C# source code.

When you make a supported change through blocks, Saga edits the
underlying C# file. You can open that file, understand how it works
and continue writing code yourself.

Consider the interactive door in [Starter Arena](Samples/StarterArena/).

Its movement speed is defined in
[DoorController.cs](Samples/StarterArena/Scripts/DoorController.cs).

```csharp
private const float Speed = 2.5f;
```

Change the speed to `5.0` through the Values tab and the door moves
twice as fast.

Want the door to open only when a player has a key?
Write that rule in the same script.

Visual Blocks support a growing subset of C#. More complex
behaviors can be written directly in code.

[Learn how Visual Blocks work](SagaWiki/library/editor/csharp-and-visual-blocks.md)

## Multiplayer from the beginning

Multiplayer is a central part of Saga's design.

The engine includes foundations for server-authoritative simulation,
player ownership, replicated state, movement prediction and
local multiplayer testing.

### Inside a multiplayer game

[Coin Rush Arena](Samples/CoinRushArena/) is a small multiplayer
game where up to four players compete to collect coins during
a 60-second round.

Each player controls a character. The server manages the round,
decides who collects each coin and shares the scores with everyone.

The game keeps its shared state in ordinary C# fields.

```csharp
[Sync] public RoundState Round;
[Sync] public float TimeLeft = RoundSeconds;
[Sync] public int RedCoins;
[Sync] public int BlueCoins;
[Sync] public int GreenCoins;
[Sync] public int YellowCoins;
```

Explore the implementation.

- [Game rules and scoring](Samples/CoinRushArena/Scripts/CoinRushGame.cs)
- [Player movement](Samples/CoinRushArena/Scripts/Runner.cs)
- [Player interface](Samples/CoinRushArena/Scripts/CoinRushHud.cs)

The [sample guide](Samples/CoinRushArena/README.md) covers solo
play, local multiplayer testing, hosting and current limitations.

## Build your world

Saga brings together tools for creating 2D and 3D scenes, adding
gameplay behaviors and working with reusable content.

The Kit provides ready-made objects such as players, doors,
coins, checkpoints and jump pads.

[Saga Assets](Engine/Content/Editor/SagaAssets/) includes characters,
props, buildings and environments with 2D artwork and 3D models.

The content pipeline and editing tools are under active development.

## Your game, your infrastructure

We believe creators should have control over where their games
run and how they reach their players.

Saga is being built around four principles.

- **Local projects.** Keep your scenes, assets and source code in
  files you can inspect, edit and version.
- **Open source.** Explore the engine, understand its internals
  and modify it to fit your needs.
- **Standalone distribution.** Build games that can run
  independently of the editor.
- **Self-hosting.** Run multiplayer games on infrastructure
  you control.

Our long-term goal is to make it possible to create, distribute
and operate a game without depending on a mandatory hosting
platform.

Single-player games remain part of that vision.

## Try Saga

Development builds are available for Windows and Linux.

- [Windows x64](https://nightly.link/ardaonly/SagaEngine/workflows/product/main/saga-windows.zip)
- [Linux x64](https://nightly.link/ardaonly/SagaEngine/workflows/product/main/saga-linux.zip)

These builds come from the latest successful
[Product workflow](https://github.com/ardaonly/SagaEngine/actions/workflows/product.yml)
and may lag behind the current `main` branch.

Published versions can be found on the
[Releases page](https://github.com/ardaonly/SagaEngine/releases).

### Sample projects

| Project | Explore |
| --- | --- |
| [Empty Project](Samples/EmptyProject/) | A starting point for your own game. |
| [Starter Arena](Samples/StarterArena/) | Interactive objects, scripting and gameplay fundamentals. |
| [Coin Rush Arena](Samples/CoinRushArena/) | Multiplayer gameplay, player ownership and synchronized scores. |
| [Retro Raid](Samples/RetroRaid/) | A first-person shooter in plain C#: mouse look, ray shots, monsters, keys, doors and sound, plus a pink second episode made only with new settings and colors. |
| [Arena Rush](Samples/ArenaRush/) | Gameplay systems, packages and authoring workflows. |
| [Multiplayer Sandbox](Samples/MultiplayerSandbox/) | A yard for two or more players: find the key and the door opens for everyone. |

## Under the hood

Saga is built with a modular C++ core, a Qt-based editor and
a separate game runtime.

| System | Technology |
| --- | --- |
| Engine | C++20 |
| Gameplay scripting | C# |
| Visual programming | Source-backed Visual Blocks |
| Editor | Qt 6 |
| Rendering | Diligent Engine |
| Simulation | Entity Component System |
| Networking | Server authority and state replication |
| Build system | CMake and Conan |

The editor and game runtime run as separate processes.

Projects describe their source files and dependencies, while
the runtime consumes prepared game artifacts.

[Repository map](SagaWiki/library/start/repository-map.md) ·
[Architecture](SagaWiki/library/architecture/ownership-and-dependencies.md)

## Project status

Saga is under active development.

Current priorities include improving the creation experience,
expanding Visual Blocks and C# integration, strengthening multiplayer
reliability and making standalone distribution more dependable.

- [Changelog](CHANGELOG.md)
- [Automated tests](https://github.com/ardaonly/SagaEngine/actions/workflows/tests.yml)
- [Test results](https://ardaonly.github.io/SagaEngine/status.html)
- [Known limitations](SagaWiki/library/governance/non-claims.md)
- [Technical debt](SagaWiki/library/governance/technical-debt.md)

## Build from source

Clone the repository with its submodules.

```sh
git clone --recurse-submodules https://github.com/ardaonly/SagaEngine.git
cd SagaEngine
```

### Windows

The primary development environment uses:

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

## Repository layout

| Directory | Contents |
| --- | --- |
| [Engine](Engine/) | Engine source, editor, runtime and managed components. |
| [Samples](Samples/) | Example games and reference implementations. |
| [Tools](Tools/) | Scripting, packaging and development tools. |
| [Tests](Tests/) | Integration, architecture and performance tests. |
| [SagaWiki](SagaWiki/) | Documentation and technical references. |
| [Config](Config/) | Build profiles and repository configuration. |

## Contributing

Saga welcomes contributions from developers, artists, technical
creators and anyone interested in making game development more
accessible.

Bug reports, reproducible examples, documentation improvements
and feedback on the creation experience are welcome.

Start with the [contributing guide](.github/CONTRIBUTING.md)
and the [repository map](SagaWiki/library/start/repository-map.md).

## License

SagaEngine is an open-source project with a mixed-license structure.

The core engine uses the [Mozilla Public License 2.0](LICENSE).
Saga-owned sample projects use the [MIT License](Samples/LICENSE).

Bundled artwork and third-party dependencies have their own
licensing terms.

See [LICENSING.md](LICENSING.md) and
[Third-Party Notices](LICENSES/THIRD_PARTY_NOTICES.md) for details.
