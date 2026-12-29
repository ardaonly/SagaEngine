---
title: Build, package, and publish toolchain
status: guide
owner: SagaWiki
reviewed_against: 0.0.11-post-cutover
---

# Build, package, and publish toolchain

Tool ownership is intentionally split. SagaTools dispatches registered tools without absorbing their behavior, Conan resolves third-party C++ dependencies, CMake declares and builds targets, focused developer checks enforce repository contracts, AssetPipeline produces deterministic Runtime-compatible manifests, SagaProjectKit validates project manifests, SagaScript owns script workflows, and SagaPackager stages package outputs. Forge is an optional experimental workflow frontend and is not part of SagaEngine's build path.

## Dispatcher boundary

`Tools/SagaTools` provides the `tools` dispatcher and a flat registry. It can list, locate, install through a registered bootstrap, or launch an owning tool while forwarding arguments. It is not an orchestrator or build system. Removing the dispatcher must not make the underlying tools impossible to invoke directly. Its detailed setup and registry discovery rules remain in `Tools/SagaTools/README.md`.

## AssetPipeline boundary

`SagaAssetPipelineLib` allocates stable asset identifiers and writes identity, asset, and package manifests accepted by current Runtime loaders. It does not perform arbitrary source import/cooking or package staging. See [Asset pipeline and manifest generation](../reference/asset-pipeline-and-manifest-generation.md).

## Build ownership

### Snapshot-only project builds

The Qt-free `StandaloneBuildCoordinator` is the shared project-build boundary for the Editor and the `SagaStandaloneBuild` command-line entry. Capture requires saved source, validates the current package generation, inventories and hashes project inputs, binds the selected validated BuildProfiles entry and private tool/runtime identities, and checks the workspace and package identities again before accepting the snapshot.

Compilation consumes one materialized snapshot through the existing SagaProjectKit, SagaScript, SagaPackager, and Play preparation owners. A unique owned staging directory, explicit publish journal, candidate directory, and recoverable previous-output rename protect the last valid output. Root, repository, project-source, collision, and symlink output paths are rejected before mutation. Cancellation or verification failure does not publish a candidate.

`StandaloneManifest.saga.json` separates publication-time metadata from the stable content identity. Reproducibility is classified only after comparing two outputs from the same snapshot. A content-addressed semantic match is not reported as byte reproducibility when local envelopes, publication paths, or other artifacts differ.

### Export Game in the editor

**File > Export Game…** opens a preview. Choose a game name, an optional
launch file name, an output folder and whether to create a ZIP. Press
**Export** to save the project and settings and build in the background.
The first standalone profile is used when present. A new project gets a
default profile. The output folder defaults to `Saga Exports` in your home
folder. Your absolute output path stays out of the project settings.

Choose a **Build profile** in the **General** tab. The two profiles share
the launcher name, icon, title, studio and version. Each remembers its own
Windows console, content packaging and ZIP settings.

| Profile | Example output folder | Windows console default | ZIP default | Game scripts |
| --- | --- | --- | --- | --- |
| **Release** | `My game 12` | On demand | On | Optimized C#, no project PDB |
| **Development** | `My game 12 (Dev)` | Always open | Off | Debug C#, portable PDB, private .NET runtime |

Existing projects open in **Release** and keep their previous choices.
The editor remembers the last profile in `gameExport.mode`. Development
skips NativeAOT. The engine executable keeps its original build configuration.
Use Development for private testing. The PDB beside the game assembly
contains source document names and line mappings. Keep it with the DLL
when moving the game. The exporter leaves the C# source files behind.

Development writes `Data/Project/Diagnostics/build.json` with the snapshot ID,
the symbol path and the hashes of the DLL and PDB. Look in that directory
for `startup-ready-v1.json` and `runtime-result-v1.json` after running the game.

On Windows, a game called `My game 12` produces `My game 12.exe` and a
`Data` directory. Keep them together. The EXE runs the game directly without
a command script. An empty launch file name follows the game name.
The **Game identity** tab sets the window title, studio and version.
Leave the title empty to use the game name. The version takes three or
four numbers, such as 1.0.0 or 1.0.0.1, each between 0 and 65535.
Windows also shows these values in the executable's file properties.

On Windows, choose a square PNG or ICO (16 to 4096 pixels). The editor
stores a 256 px PNG in the project's build profile, so the source image
can move. The EXE and game window share this icon. Remove it to use
the default system icon. The preview changes immediately. Changes are
saved when you choose **Export**.

`BuildProfiles.saga.json` stores the **Game console** choice in
`gameExport.consoleMode` for Release and `gameExport.development.consoleMode`
for Development.

| Choice | Normal launch | Launch with `--console` |
| --- | --- | --- |
| Disabled | Hidden | Hidden |
| On demand | Hidden | Visible |
| Always open | Visible | Visible |

For example, in PowerShell run `& '.\My game 12.exe' --console` to see
diagnostics on demand. Other game arguments pass through to the runtime.
On Linux the default launcher is `run` and the shell controls the terminal.
Keep the launcher beside `Data` on both platforms. The ZIP includes a short
guide at `Data/How to play.txt`.

The optional ZIP sits beside the export folder. Extract the entire archive
before playing. A ZIP error, including the 4 GB limit, leaves the game folder
intact. Export failures appear in Problems under `export`.

### Test the exported game

**Export** leaves the game closed. **Export & Run** repeats the same checks,
publishes the folder, finishes any requested ZIP and opens the shipped
launcher. Cancelling or failing to finish a ZIP skips automatic startup.
If the folder was published, it remains available for a manual test.

The result page shows the launcher, profile, file count, size and archive.
Use **Open folder** or **Open ZIP location** to inspect the output. **Run again**
reuses the same folder. Choose **Back to settings** to change
options and rebuild. Each test checks the launcher, runtime, launch settings
and required envelopes against this export's hashes. A changed or moved
launcher requires another export. These checks help catch stale builds.
They do not authenticate arbitrary files added to the folder.

- **Game + Server** runs the player by default. Select the server checkbox
  to test its dedicated launcher instead. One test can run at a time.
- **Dedicated Server** starts the server. A test can listen on the configured
  UDP port. It skips automatic port forwarding and leaves the stop file
  used by manually launched servers alone.
- **Export & Join** asks for the destination and player name on the result
  page. Select **Join** to connect. The editor does not save those fields.
- On Windows, **On demand** exposes a console checkbox for manual tests.
  **Always open** and **Disabled** keep their usual behavior. On Linux the
  editor captures the launcher's output without opening a terminal.

Running means the runtime reported ready for this session and launch
manifest. The editor waits up to 90 seconds for that signal. A test has
a 24-hour limit. **Stop** and closing the dialog request a graceful stop
and allow five seconds before terminating an unresponsive process.

Use **Open reports** after a test to inspect `ready.json`, `result.json`
and any captured `launcher.log`. Each attempt uses its own `Saga-export-<id>`
folder under the system temporary directory. The reports can contain paths
and game output. Review them before sharing and remove them when no longer
needed. **Copy details** copies the summary and current status.

### Checks before export

Open **Checks** to inspect the pending export. Checks run in the background
when the window opens and after you edit settings. They read the saved
project and package files without saving changes or starting a build.
Use **Check again** after fixing files outside the editor. Point to an item
to see the affected path.

- **Blocked** disables Export. Check the project lock, selected package
  manifest, C# bridge, private tools, runtime and output location. Choose
  another folder if it belongs to a different distribution or profile.
- **Warning** allows Export. Replacing a previous game also replaces any
  saves and edited server settings inside its folder. Copy those files
  elsewhere first. On Windows, missing NativeAOT tools allow a managed
  Release build with a private .NET runtime.
- **Passed** covers the checks shown. Free space is a reading for the
  destination drive. The minimum check covers two copies of the runtime
  during staging. Game assets, build tools and ZIP creation need more space.

**Export** repeats the checks before saving. The build still verifies its
inputs, compiles scripts and checks the full file inventory at publication.
Only the build can recover an interrupted export. Opening Checks leaves
the recovery journal untouched.

### Content packaging

Choose **Pack game content into Content.pak** on the General tab. Release
enables it by default. Development leaves cooked objects as individual files
for inspection. These choices are independent of ZIP creation.

The export stores each unique cooked object once in `Data/Project/Content.pak`.
This includes scenes, input maps, meshes, materials and the descriptions of
UI and audio sets. UI resource files, sound banks, clips and game libraries
remain separate so their loaders can open them by path. Loose files still
have to match the game's manifest. This option does not enable arbitrary
mod overrides.

The exporter checks the source hashes, writes a sorted index and reads each
object back before publishing. The runtime checks the index at launch and
checks each requested object's SHA-256 before decoding it. A packed game
does not extract objects or fall back to loose copies. The pack holds up to
262144 objects of at most 512 MiB each. It stores uncompressed bytes.
These checks detect corruption and provide no encryption or signature.

### Distribution and multiplayer

Choose **Distribution** in the **General** tab. New projects start with
**Game Only**. Projects that already saved export preferences before these
choices were added open with **Game + Server**. Each choice has a separate
folder and optional ZIP. Development adds ` (Dev)` after the distribution
suffix. The launcher name can be customized independently.

| Distribution | Example folder | Windows entry point | Linux entry point |
| --- | --- | --- | --- |
| Game Only | `My game 12` | `My game 12.exe` | `./run` |
| Game + Server | `My game 12 (Host)` | `My game 12.exe`, `Data/Join.exe` and `Data/Server/Start Server.exe` | `./run`, `./Data/join` and `./Data/Server/start-server.sh` |
| Dedicated Server | `My game 12 (Server)` | `My game 12 Server.exe` | `./start-server` |
| Join Server (Client) | `My game 12 (Client)` | `My game 12.exe` opens the join window | `./run` prompts for the address |

Game Only and Client omit the server tools. A dedicated server starts
headless and includes the shared game runtime and assets. All four choices
use the same runtime binary. The selection controls how the game launches
and which tools ship. Keep the complete export together.

**Joining a game.** Enter a code or server address and a player name in the
Windows join window. For unattended use, pass `--net-join 192.168.1.20:27015
--player-name Ada` to the client EXE or `Data/Join.exe`. On Linux, run
`./Data/join 192.168.1.20:27015 Ada` in the combined package or
`./run 192.168.1.20:27015 Ada` in the client package.

**Hosting a game.** The **Server** tab is available for both hosting options.
It sets the UDP port (1–65535, default 27015), player limit (1–64, default 8)
and visibility range (0–100000 metres, default 0 for all objects).
Hosts can edit `Data/Server/server-settings.txt` and restart the server.

Automatic port forwarding starts disabled. To request forwarding from a
compatible router, enable **Request automatic port forwarding (UPnP)** or
set `open-port=yes`. This can expose the server to the internet. The server
prints a join code when forwarding succeeds. LAN players can use a local
IP address and port directly.

On Windows, the server requests its own console when **Game console** is
**On demand** or **Always open**. Choose **Disabled** to hide it. Use
`Data/Server/Stop Server.exe` or `./Data/Server/stop-server.sh` for a graceful
shutdown. The stop request only targets the host.

### Native game code

On Windows a Release export can compile the game's C# and the script bridge ahead of
time with NativeAOT into one machine-code library, `Native/GameCode.dll`. The
runtime loads it directly, so the exported game ships no .NET runtime and no
IL assemblies, which keeps the code much harder to read back. The exporter
writes `Native/native-scripts-v1.json` with the library hash and the hashes of
the script assembly, runtime config and bridge it was compiled from; the
runtime refuses to start (`Runtime.Launch.NativeScriptsMismatch`) when the
library or those hashes do not match the launch manifest.

The ILCompiler toolchain is installed with Saga under `toolchains/NativeAot`.
Linking also needs the MSVC linker and the Windows SDK, which Saga cannot
redistribute. When they are missing the export still succeeds with the IL
assemblies and the .NET runtime, says so, and offers a one-click install of the
Visual Studio C++ Build Tools through winget.

### Building and running a project from the command line

A project is built with one validated profile from its `BuildProfiles.saga.json`.
The smallest valid file declares a plain standalone build:

```json
{
  "schemaVersion": 1,
  "profiles": [{ "id": "standalone", "kind": "Standalone" }]
}
```

`Diagnostics` and `Benchmark` profiles additionally declare measurement
counters; any declared profile can drive a build. From a configured build tree:

```sh
export SAGA_ENGINE_VERSION="$(tr -d '[:space:]' < VERSION)"
build/RelWithDebInfo-$SAGA_ENGINE_VERSION/bin/SagaStandaloneBuild \
  --project MyGame/MyGame.sagaproj --profile standalone \
  --output MyGame-build \
  --runtime build/RelWithDebInfo-$SAGA_ENGINE_VERSION/bin/SagaRuntime --rid linux-x64
MyGame-build/run
```

Add `--export-mode Development` or `--export-mode Release` to override the
saved profile for this invocation. Use a separate `--output` for each profile.
The command uses that exact path and refuses to replace a build from the
other profile. `--profile` selects the named project build entry and
`--configuration` describes the engine configuration. The JSON report
includes `exportMode`, `distribution`, `scriptBackend` and `packContent`.
Use `--content packed` or `--content loose` to override content packaging
for a single export. The `size` object reports `contentObjects` and
`contentBytes` for unique cooked objects, `packBytes` for the archive
(zero for loose files), and `files` and `totalBytes` for the complete
game folder before creating a ZIP.

The optional `--distribution` override accepts `GameOnly`, `GameAndServer`,
`DedicatedServer` or `Client`. Use a different `--output` for each distribution.
The CLI preserves the saved project settings. Existing exports with another
profile or distribution are left intact. Move legacy combined exports aside
if you want to reuse their previous location for Game Only.

On Windows the game launcher defaults to `MyGame-build\MyGame.exe` for
a project named MyGame. The runtime lives at `Data\bin\SagaRuntime.exe`.
On Linux the launcher defaults to `MyGame-build/run` and the runtime lives at `Data/bin/SagaRuntime`.

Failures are printed on standard error. The JSON report goes to standard
output. The compiled project artifacts live in `Project` beside `bin`.
Managed builds carry a private `runtime/dotnet` alongside them.
`StandaloneRun.saga.json` records the runtime and envelope paths relative
to its own directory, `Data`.

The launch envelope records its paths relative to its own folder and the
launcher uses paths relative to itself, so a published build can be moved or
copied as a folder. Current limits: the runtime binary is copied as built (a
RelWithDebInfo runtime is large and unstripped); on Linux, native
shared-library dependencies of SagaRuntime are not bundled; the game writes
its logs and results inside its own folder, so it needs a writable location.

This capability builds a verified local standalone project artifact. It does not claim platform signing, installers, cross-machine reproducibility, console targets, or public distribution readiness.

Windows is the primary development platform (`windows-msvc-14.38` preset, `scriptsuild.ps1`); Linux is the secondary platform (`linux-gcc` preset). Install dependencies with Conan, then configure and build with CMake. Source lists and link visibility belong to the owning module `CMakeLists.txt`; top-level files should compose modules rather than absorb implementation ownership.

```sh
conan install . --profile:host=Config/conan/profiles/linux-gcc --build=missing
export SAGA_ENGINE_VERSION="$(tr -d '[:space:]' < VERSION)"
cmake --preset linux-gcc
cmake --build --preset linux-gcc --parallel 2
```

The repository `shell.nix` is used only by the Linux (Nix) build lane in GitHub Actions.

Generated build directories are disposable output. They must not become inputs to source review or Wiki generation.

## Package boundary

SagaPackager consumes validated project/package inputs and can accept optional externally produced governance evidence. It does not create that governance report, and no bundled policy kit should be inferred. Package staging must preserve source identity and fail clearly on invalid or missing required evidence.

The only project manifest input is `.sagaproj` schema version `0`; legacy manifest filenames are rejected rather than discovered as fallbacks. `sagapack stage` and `sagapack publish-check` are the canonical staging and readiness commands. Launcher does not own alternate `--stage-packages` or `--publish-check` workflows.

## Publish boundary

Publishing is a gated operation over a known package and evidence set. Historical publish documents provide durable lessons about explicit inputs, dry runs, and immutable results, but they are not proof of a currently shipped distribution service. Current commands and profiles in the repository take precedence over old examples.

## Linux distribution evidence chain

The current Linux path separates four results: a staged distribution layout, package preflight, archive/checksum generation, and smoke verification from an unpacked archive. Preflight records required, available, and missing inputs; it is not the package itself. The smoke verifies checksum, archive root/layout, required executable bits, limited help commands, and named sample/tool workflows. Each stage records limitations, and a successful checksum proves integrity of those bytes—not runtime, editor, server, or release readiness.

The staged tool surface contains launchers for `sagaproject`, `sagascript`, and
`sagapack`, their published DLL/runtime metadata, and one Saga-owned
`Microsoft.NETCore.App` 10.0.10 runtime under `runtime/dotnet`. CMake acquires
the pinned `linux-x64` runtime archive only while preparing the build/package
stage and verifies its SHA-512 before traversal-safe extraction. Product
execution performs no download and requires no machine-global .NET installation.
Python packaging copies this CMake-owned stage instead of publishing or
discovering tools independently.

Developer-tree and distribution wrappers both launch the private host plus the
tool DLL with multilevel lookup disabled. Installed execution ignores PATH,
`SAGA_DOTNET`, and conflicting `DOTNET_ROOT` values. SDK, ASP.NET, source,
managed apphosts, and unrelated executable payloads are forbidden from the
distribution.

## Coding and repository hygiene

Keep public/private includes consistent with ownership, use formatters for mechanical style, and keep generated or local audit output out of commits. A wrapper should route to the owning tool, not grow a second implementation.

Shader text kept in C++ raw strings (`R"(...)"`) must stay inside MSVC's limits:
at most 16380 bytes for one literal and 65535 bytes for literals written next to
each other. Past that MSVC stops with C2026 while GCC and Clang build fine, so a
long shader is split into `)" R"(` pieces between two functions. The
`long-literals` check of `Tools/Developer/CI/check_repository_hygiene.py` runs on
every push and fails the hygiene job before the Windows build does.

## Detailed references

- [Build, package, and distribution contracts](../reference/build-package-and-distribution-contracts.md)
- [Engineering conventions and contract review](../reference/engineering-conventions-and-review.md)
- [Licensing, contribution, and third-party governance](../reference/licensing-contribution-and-third-party.md)

## Releasing Saga Engine

Saga has one version number, in the root `VERSION` file (for example
`0.0.11`). Nothing else holds the engine version: CMake, Conan, the
executables and the package metadata all read it from there.

### Editor preview channel

Set the single line in `Config/ReleaseChannel.txt` and rebuild. Use
`Pre-Alpha 1`, `Pre-Alpha 2`, `Alpha 1`, `Beta 1` or `RC 1` for a numbered
preview. Use `Stable` to turn off the welcome notice and both badges.
Each user confirms once per numeric version and preview. Rebuilding the
same preview keeps that choice. Closing the notice cancels startup.

The channel applies to the editor only. It leaves `Saga --version`,
package names, Git tags, GitHub release status and exported games alone.

### Development builds and releases

- `VERSION` always names the **next** release being worked on.
- Every normal build is a development build. `Saga --version` prints
  `Saga 0.0.11-dev+1a2b3c4d`, where the part after `+` is the commit.
- A build of a commit tagged exactly `v<VERSION>` is a release build and
  prints `Saga 0.0.11`.

### Day to day

When you change something a user would notice, add one line under
`## [Unreleased]` in `CHANGELOG.md`, in the Added, Changed, Fixed or Removed
group. That is the only bookkeeping.

### Cutting a release

Example: releasing `0.0.11`.

1. Make sure `main` builds, `scripts\test.ps1` passes, and the installer from
   `scripts\package.ps1` installs and starts Saga.
2. In `CHANGELOG.md`, rename `## [Unreleased]` to `## [0.0.11] - 2026-12-05`
   (today's date) and add a new empty `## [Unreleased]` above it.
3. Check `VERSION` contains `0.0.11`.
4. Commit and tag:

   ```powershell
   git commit -am "chore(release): 0.0.11"
   git tag v0.0.11
   git push origin main v0.0.11
   ```

5. Pushing the tag starts the **Release** workflow on GitHub. It checks that
   the tag matches `VERSION` and that `CHANGELOG.md` has a `## [0.0.11]`
   section, builds Windows and Linux, checks `Saga --version`, runs the
   [Windows package tests](#windows-package-tests), and publishes
   `SagaSetup-0.0.11.exe`, `Saga-0.0.11-windows-x64.zip` and
   `SAGA-linux-x64-v0.0.11.tar.gz` as a GitHub Release whose notes are that
   changelog section.
6. Start the next version: set `VERSION` to `0.0.12`, commit
   (`chore: start 0.0.12`) and push.

If the workflow fails, nothing is published. Fix the problem on `main`, then
move the tag to the fixed commit (`git tag -f v0.0.11` and
`git push -f origin v0.0.11`) to run it again. Never move a tag after its
release has been published; release a new patch version instead.

### Windows package tests

After every build of `main`, and before a release is published, GitHub uses the
finished Windows package on machines that did not build it
(`.github/workflows/windows-package-tests.yml`):

- **Windows package on a clean machine** looks for DLLs the package needs but
  does not bring, then starts `Saga` and `SagaRuntime`. It also warns when the
  download or the start time grew by more than 5%.
- **Windows installer** installs `SagaSetup-<version>.exe` silently, opens Saga,
  uninstalls it and checks that no file, shortcut or registry entry is left.
- **Windows first game** exports the packaged StarterArena sample and plays the
  exported game headless.

Visual Studio and .NET are hidden from every program in these tests. To run one
yourself, for example on a package from `scripts\package.ps1 -ZipOnly`:

```powershell
python Tools\Developer\CI\windows_package_test.py start --package dist
```

### Choosing the next number

- `PATCH` (0.0.11 → 0.0.12): fixes and small additions.
- `MINOR` (0.0.12 → 0.1.0): a notable new capability or a breaking change
  while Saga is still before 1.0.
- `MAJOR` (→ 1.0.0): when Saga promises a stable public surface.

### Known limitation

The built-in distribution packages under `Engine/Distribution/Packages/` and
some editor code still name the engine version (`0.0.11`) directly. Until
they read it from `VERSION`, changing `VERSION` also means updating those
copies; `git grep -n "0\.0\.11"` lists them.
