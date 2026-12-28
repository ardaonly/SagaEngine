# Repository map

Where things live in the SagaEngine repository, and where new code goes.

## Top level

| Folder | What is in it |
| --- | --- |
| `Engine/Source/Runtime` | Runtime modules: the engine the game runs on. |
| `Engine/Source/Editor` | Editor modules: Saga Studio and everything behind it. |
| `Engine/Source/Programs` | The programs: `SagaLauncher` (built as `Saga`), `SagaRuntime`, `SagaCheck`, `SagaStandaloneBuild`, `SagaToolchainDoctor`, `SagaSandbox` and `SagaEditorLab`. |
| `Engine/Managed` | The C# API that behaviors use, and the NativeAOT toolchain for exported games. |
| `Engine/Distribution/Packages` | Saga's own packages: gameplay foundations, networking and physics. |
| `Engine/Content` | What ships with the editor and the runtime: Saga Assets, icons, fonts, the logo and runtime content. |
| `Tools` | The project tools (`SagaProjectKit`, `SagaScript`, `SagaPackager`), packaging, licensing and developer checks. |
| `Tests` | Tests across modules: architecture, contracts, integration, GPU, fuzzing, load and performance. |
| `Samples` | Example projects and the 3D and 2D templates, under the MIT license. |
| `SagaWiki` | This wiki: the Markdown pages and the reader that shows them. |
| `Config` | Conan profiles, toolchain versions, licensing policy, module rules and the release channel. |
| `cmake` | CMake modules, presets helpers and the test suite definitions. |
| `scripts` | Build, test, package and wiki entry points for Windows and Linux. |
| `Vendor` | Third-party code kept in the repository or as submodules: Diligent Engine, Box2D, meshoptimizer, SMAA, XeGTAO. |

## Inside a module

Every runtime and editor module has the same shape:

```text
Engine/Source/Runtime/Input/
  CMakeLists.txt          the module's targets and its dependencies
  Public/SagaEngine/...   headers other modules may include
  Private/SagaEngine/...  the implementation
  Tests/                  the module's own tests
```

A header in `Public` is a promise to other modules; keep it small and free of
Qt and vendor types. Editor modules use `SagaEditor/...` and Qt-facing ones
`SagaEditorQt/...` instead of `SagaEngine/...`.

## Where new code goes

| You are adding | Put it in |
| --- | --- |
| A rule the game follows at run time | The runtime module that owns it, with a test in its `Tests`. |
| Something a behavior can call from C# | `Engine/Managed/SagaScript.RuntimeBridge`, or a package under `Engine/Distribution/Packages`. |
| An editor panel or a change to one | `EditorQt` for the widget, `EditorAuthoring` or `EditorCore` for the logic behind it. |
| A new Kit part or template | `Engine/Source/Editor/EditorAuthoring/Private/SagaEditor/Kit`. |
| A check on how a project is built | `Tools/SagaProjectKit`, `Tools/SagaScript` or `Tools/SagaPackager`, with a test next to the tool. |
| A repository check for CI | `Tools/Developer`. |
| An example | A new folder under `Samples` with its own `README.md`. |

## Generated files

`Build/` folders in projects, the CMake build trees and `SagaWiki/index.html`
are generated. Edit the sources and generate them again; never edit the
output by hand. A sample's `SagaPackage.lock` is the one generated file that is
committed, because it pins the exact packages the sample was checked with.
