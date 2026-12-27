# SagaEngine

**Multiplayer isn't a plugin here.**

Saga is an open-source game engine for co-op and multiplayer games.
The server, the shared game state and multiplayer testing are part
of the engine, so you build your game instead of wiring up networking.
Start with Visual Blocks, grow into real C#, and ship your game with
its own server.

[Download](#try-saga) ·
[Documentation](https://ardaonly.github.io/SagaEngine/) ·
[Samples](Samples/) ·
[Build from source](#build-from-source) ·
[Contributing](#contributing)

> [!NOTE]
> Saga is in early development. Expect breaking changes, incomplete
> workflows and experimental features. Multiplayer, standalone
> distribution and self-hosting are still evolving.

## Who Saga is for

**Solo developers and small teams making games to play with friends.**
Co-op horror, party games, arenas, heists. The kind of game a few
people make in months and thousands of people play together.

**Creators who want to own what they make.** If you have built games
on a platform and want your own game, your own players and your own
server, Saga gives you the tools without the platform.

**People who are learning.** Start by connecting blocks, read the C#
they write, then write your own. You never have to switch tools.

Saga can also make single-player games and 2D or 3D projects.
Multiplayer is simply where it puts its effort first.

## Why multiplayer is hard, and what Saga does about it

Small teams that add online play to their game tend to hit the same
walls.

| The usual problem | What Saga does |
| --- | --- |
| Players see different things because state drifts out of sync. | The server owns the game. Shared values are ordinary C# fields marked `[Sync]`, and players who join late get the current values. |
| A player's machine can cheat because it is trusted. | Game rules can run only on the server. A player asks, the server decides. |
| Testing means building, copying and launching several windows by hand. | Choose **Play > Server + 2 Players** and the editor starts a server and two player windows. |
| The networking layer is a separate plugin with its own rules. | Multiplayer is in the engine, the editor and the samples from the start. |
| Friends cannot reach your computer without router settings. | The exported server asks your router to open its port and shows a join code to share. |
| Your game depends on someone else's servers. | An exported game includes its own server folder with start and stop scripts. |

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

## A multiplayer game in a few files

[Coin Rush Arena](Samples/CoinRushArena/) is a small multiplayer
game where up to four players compete to collect coins during
a 60-second round.

The server runs the round and decides who collects each coin.
The scores reach every player through ordinary C# fields.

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

- **Local projects.** Your scenes, assets and source code live in
  files you can inspect, edit and version.
- **Open source.** Explore the engine, understand its internals
  and modify it to fit your needs.
- **Standalone distribution.** Build games that run without the editor.
- **Self-hosting.** Run multiplayer games on infrastructure you control.
- **No account, no revenue share.** Saga does not ask for either.

## What Saga doesn't do yet

Being honest about the gaps helps you decide.

- Joining with a code needs a router that allows UPnP. Without it,
  or when your provider shares one address between homes, friends
  outside your network need a forwarded port. No Steam integration yet.
- Windows and Linux only. No macOS, web or mobile builds.
- One developer works on Saga today.

See [known limitations](SagaWiki/library/governance/non-claims.md)
for the full list.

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
