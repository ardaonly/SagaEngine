# Command-line tools

Everything the editor does can also be done from a terminal, which is how
the tests and the build machines use Saga. The programs sit in the `bin`
folder of a Saga download or of your own build; the C# tools have launchers
under `Tools/` in the repository.

## Programs

| Program | What it is for |
| --- | --- |
| `Saga` | The editor: Home and Saga Studio. `Saga --version` prints the version. |
| `SagaRuntime` | The game runtime. Play, Saga Check and exported games all run it. `--help` lists its options. |
| `SagaCheck` | Plays a project headless for a moment and lists what to fix, or checks a computer with `--setup`. See [Play and Saga Check](../make/play-and-check.md). |
| `SagaStandaloneBuild` | Exports a project, as **Export Game** does. See [Exporting a game](export.md#exporting-from-the-command-line). |
| `SagaToolchainDoctor` | Lists the tools Saga needs on this computer and what is missing. `--json` writes the report. |
| `SagaSandbox` | Runs single engine scenarios for engine development. |
| `SagaEditorLab` | Runs editor scenarios and checks for editor development. |

## SagaRuntime

```sh
SagaRuntime --help
```

The options you are most likely to use:

| Option | What it does |
| --- | --- |
| `--headless` | No window and no renderer, for a server or a test. |
| `--net-server <port>` | Host a game on this UDP port. Add `--net-open-port` for UPnP and a join code. |
| `--net-join <address or code>` | Join a game. The port defaults to 27015. |
| `--player-name <name>` | The name other players see. |
| `--net-max-players <n>` | Players a server lets in, 1 to 64. |
| `--net-interest <meters>` | Send each player only the objects this near their character. |
| `--quality`, `--render-scale`, `--vsync`, `--fullscreen` | Graphics settings, saved for the next run. |
| `--record-net <file>`, `--replay-net <file>`, `--net-tick <tick>` | Record a server or a client, and look at the recording offline. |
| `--net-cost` | Write what each object and behavior sends, once a second. |

## The project tools

Three .NET tools do the work behind Play and Export. They run on a private
.NET runtime that ships with Saga, so they need no .NET installed on the
computer.

| Tool | What it does |
| --- | --- |
| `sagaproject` | Checks a `.sagaproj` and the files it lists, resolves the project and creates projects from templates. `sagaproject validate`, `sagaproject doctor`. |
| `sagascript` | Reads, checks and compiles the C# behaviors, and serves the Code Box and the Blocks tab. `sagascript analyze`, `sagascript compile`, `sagascript project-blocks`. |
| `sagapack` | Resolves and checks packages, cooks scenes and stages a project for the runtime. `sagapack lock-verify`, `sagapack compile-scenes`, `sagapack stage`, `sagapack publish-check`. |

Each prints its own help with `--help`, and its README under `Tools/` lists
every command.

## SagaTools

`Tools/SagaTools` is a small dispatcher that finds the tools by short names,
so you do not need to remember their paths:

```sh
python3 Tools/SagaTools/setup.py     # once: builds it and prints the PATH line
tools list                           # what is registered and where
tools where sagapack
```

It needs Rust (`cargo`) and Python 3 to set up.

## SagaSandbox

SagaSandbox opens **Render Playground** by default. Pass a scenario name to
open another, and `--list-scenarios` to see them all without a window:

```sh
SagaSandbox --list-scenarios
SagaSandbox render_playground    # fly with W A S D and read the render stats
SagaSandbox replay_lab           # scrub recordings and look at network events
SagaSandbox rml_ui               # menus, keyboard focus and text input
```

The downloads page in the [README](../../../README.md#sagasandbox) has a
standalone SagaSandbox build for Windows and Linux.

## Scripts in the repository

| Script | What it does |
| --- | --- |
| `scripts\build.ps1` | Builds Saga on Windows. |
| `scripts\test.ps1` | Runs the tests on Windows. Extra arguments go to CTest, such as `-L suite-quick`. |
| `scripts\package.ps1` | Makes the Windows ZIP and installer. |
| `scripts/build`, `scripts/test`, `scripts/package` | The same on Linux. |
| `scripts/wiki build` and `scripts/wiki verify` | Build and check this wiki. See [Writing SagaWiki](../engine/documentation.md). |
| `Tools/Developer/ScriptApi/script_api_cheatsheet.py` | Writes the C# API cheatsheet. See [Behaviors in C#](../scripting/behaviors.md#the-api-cheatsheet). |
