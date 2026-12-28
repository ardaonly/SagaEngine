# How Saga is built

Saga is written in C++20, with C# for game code and the project tools, and
Qt 6 for the editor. This page is the map for working on the engine: which
program does what, how a project becomes a running game, and which module
owns which part.

## Processes

The editor and the game never share a process.

| Process | Role |
| --- | --- |
| `Saga` | The editor, Home and Saga Studio in one Qt application. Its viewport draws with the real renderer through a native window. |
| `sagaproject`, `sagascript`, `sagapack` | .NET tools the editor starts for checking, compiling and preparing a project. `sagascript` also runs a long-lived language service for the Code Box and the Blocks tab. |
| `SagaRuntime` | The game. Play, Saga Check, the server and exported games all run this same program. |

So a crash in a game cannot take your unsaved scene with it, and what you
test in Play is what you ship.

## From files to a running game

1. **Check.** `sagaproject` loads the `.sagaproj` and every file it lists,
   and reports what is missing or broken.
2. **Compile.** `sagascript` reads the C# with Roslyn, works out what each
   behavior touches, compiles the scripts into an assembly and writes the
   binding manifests the runtime needs.
3. **Prepare.** `sagapack` checks the packages against `SagaPackage.lock` and
   cooks scenes, input maps, meshes, materials and screens into
   content-addressed files under `Build/`.
4. **Run.** The editor writes a launch manifest and starts `SagaRuntime`,
   which checks every prepared file against it and refuses project sources or
   anything that does not match.

Export Game runs the same four steps from a saved snapshot of the project
and copies the runtime beside the result.

## Runtime modules

Everything under `Engine/Source/Runtime` is a module with a `Public`
folder (its headers), a `Private` folder and its own `Tests`.

| Module | What it owns |
| --- | --- |
| `Core`, `Math`, `Diagnostics` | Platform layer, paths (UTF-8 everywhere), logging, math types, crash reports and fault handling. |
| `ECS`, `World` | The entity component system and the world facade that behaviors see. |
| `Simulation` | The fixed-step simulation, 3D and 2D physics and animation. |
| `Gameplay` | Character movement and contact tracking shared by the gameplay code. |
| `Assets`, `Resources` | Loading prepared assets and keeping them resident. |
| `Input`, `Replay` | Devices, input maps, contexts and rebinding; recording and replaying input. |
| `Render`, `RHI`, `DebugDraw` | The renderer and the graphics device layer over Diligent Engine. |
| `UI`, `Audio` | In-game screens on RmlUi, and sound on miniaudio. |
| `Scripting` | The .NET host that runs C# behaviors, and the bridge to native code. |
| `Networking`, `Replication`, `ServerAuthority` | UDP transport, state sent to clients, and the server's authority over the world. |
| `Persistence` | Saved state interfaces. |
| `SagaRuntime` | The runtime application: launch, frame loop, play sessions, and the scene components a played game reads, such as sprites and tilemaps. |

Physics runs on Jolt in 3D and Box2D in 2D.

## Editor modules

| Module | What it owns |
| --- | --- |
| `EditorCore` | Documents, undo, selection and the clients of the project tools, without Qt. |
| `EditorFramework` | Panels, docking, themes, shortcuts, workspaces and the Saga Studio layout. |
| `EditorAuthoring` | Scene editing, the Kit, tilemaps, Play, Saga Check and export. |
| `EditorQt`, `EditorQtRender` | The Qt widgets and the bridge between Qt and the renderer. |
| `VisualBlocksEditor` | The Blocks tab: reading C# as blocks and turning block edits into C# edits. |
| `EditorCollaboration` | Shared editing transactions, presence and locks. Local only for now. |
| `EditorExperimental` | Extension points that may change at any time. |

Qt types stay in `EditorQt` and `EditorQtRender`, so the rest of the editor
and the runtime build and test without Qt.

## Managed code

`Engine/Managed/SagaScript.RuntimeBridge` is the C# API that behaviors use
(`SagaBehavior`, `GameObject`, `World`, `Input`, `[Sync]` and the rest) and the
bridge to the native runtime. `Engine/Distribution/Packages` holds Saga's own
packages: gameplay foundations, networking and physics. The project tools are
under `Tools/SagaProjectKit`, `Tools/SagaScript` and `Tools/SagaPackager`.

## Rules for dependencies

- Runtime modules never depend on editor modules or programs.
- Editor modules use runtime contracts through their `Public` headers.
- Programs under `Engine/Source/Programs` only put modules together; anything
  reusable belongs in a module.
- A dependency is `PUBLIC` in CMake only when a public header needs it.
- The runtime never reads project sources and never links the authoring
  tools.

`Config/architecture/modules.toml` lists the allowed module dependencies, and
the Checks workflow fails a push that adds one that is not allowed.

## Coordinates

Saga is right-handed: `+X` right, `+Y` up, and forward along `-Z`. Rotations
in scripts and in the editor are in degrees. Clip-space depth runs from zero
to one, and counter-clockwise triangles face the camera.
