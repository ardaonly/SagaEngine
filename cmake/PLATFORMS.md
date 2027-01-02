<!-- SPDX-License-Identifier: MPL-2.0 -->
# Desktop platform work

Windows x64 and Linux x64 are the release baseline. The first additional
targets are macOS on Apple Silicon and Intel, Linux ARM64 and Windows ARM64.
Build one architecture at a time. Track editor, game runtime and standalone
export separately. A successful configure or a cross-compile only proves
that step.

## Order of work

1. Resolve the compiler target and select the matching .NET archive, SDK
   host library and runtime files. Reject incompatible packs and test all
   six targets, including failures, without changing the developer's stage.
2. Build the native platform code. Check executable lookup, application
   data paths, child processes, crash reporting and loading the C# bridge.
   Run the same checks on the two existing targets.
3. Build the editor and runtime on each target. Verify the Qt platform plugin,
   SDL input, audio and Vulkan presentation. On macOS check MoltenVK and a
   second camera window. Exercise a resize and close the second view.
4. Package into an empty directory. Launch from a path with spaces on a
   machine without the SDK. Create a project, play a C# behavior, save,
   reopen and export. Launch the exported game independently. Check all
   native libraries and tools against the target architecture.
5. Add a target to the download list only after an automated target build
   and a recorded editor, runtime and export check. Keep unsupported package
   features explicit. Track Android and browser game builds separately
   after the desktop work, with the editor running on the development PC.

## Run the host checks

Use CMake 3.28 or later, a C++20 compiler and the SDK selected by
`global.json`. The small project compiles core and editor platform code,
checks executable lookup, loads the private CLR through nethost, starts
ProjectKit, SagaScript and SagaPackager, and validates a behavior. On Linux
and macOS it also checks child environments and writes to a closed pipe.
It runs without Qt or a display.

```sh
cmake -S cmake/modules/tests/DesktopHost -B "Build/Desktop Host" -DCMAKE_BUILD_TYPE=Release
cmake --build "Build/Desktop Host" --config Release --parallel 2
ctest --test-dir "Build/Desktop Host" -C Release --output-on-failure
```

The manual **Desktop platform checks** workflow runs this project on
six native runners and checks the detected runtime identifier (RID). To
run just the offline selection tests in an existing build directory, use
`ctest -R ManagedRuntimePlatformTests --output-on-failure`.

## Configure an experimental editor build

Use a native toolchain and a separate output folder per target. Set
`SAGA_ENGINE_VERSION` to the contents of the root `VERSION` file. The
following example is for an ARM64 Mac with the compiler in the profile,
Ninja, sccache, Conan 2, the .NET SDK and a Vulkan SDK with MoltenVK.

```sh
export SAGA_ENGINE_VERSION="$(cat VERSION)"
conan install . -pr:a Config/conan/profiles/macos-clang --build=missing --output-folder=Build/macos-arm64
cmake --preset macos-arm64
cmake --build --preset macos-arm64 --target Saga SagaRuntime
```

| Preset and folder under Build | Profile under Config/conan/profiles | Target RID |
| --- | --- | --- |
| macos-arm64 | macos-clang | osx-arm64 |
| macos-x64 | macos-clang-x64 | osx-x64 |
| linux-arm64 | linux-gcc-arm64 | linux-arm64 |
| windows-arm64 | windows-msvc-arm64 | win-arm64 |

On Windows use the ARM64 MSVC developer environment with ARM64 ATL.
Windows ARM64 exports use the managed path. The NativeAOT compiler shipped
by Saga targets Windows x64.

For a cross build, keep the build machine's SDK on PATH. Set
`SAGA_DOTNET_HOST_PACK_ROOT` to the directory containing the target
`packs/Microsoft.NETCore.App.Host.<rid>` folder. A cross build also needs
a target compiler, target libraries and a compatible emulator to run tests.
Use `CMAKE_CROSSCOMPILING_EMULATOR` for the host checks. The six .NET
archives are pinned to the same release in `Config/managed-tool-runtime.json`
using [Microsoft's release metadata](https://builds.dotnet.microsoft.com/dotnet/release-metadata/10.0/releases.json).

## Initial verification on Linux x64

All six .NET 10.0.10 archives passed the SHA-512 check and runtime staging.
The following checks used separate build directories and the host project
above. The cross-link checks used each target's actual nethost library.

| Target | Toolchain and execution | Result |
| --- | --- | --- |
| Linux x64 | GCC 14, native | 7 host checks and 195 selected C++ tests passed. The main project configured and the core and math modules built. |
| Linux ARM64 | GCC 14, QEMU user mode | The same 7 host checks and 195 C++ tests passed. Child shell commands used the Linux host's shell. |
| macOS ARM64 and Intel | Zig 0.15.2, cross build | Linked the .NET and process probes for both targets. Execution on macOS is pending. |
| Windows ARM64 and x64 | Zig 0.15.2 and MinGW-w64, cross build | Linked the .NET probe for both targets. Execution with MSVC builds is pending. |

The C++ selection covers math, process paths, error text, crash reporting,
project transactions and tool processes. The Linux packaging tests also
rejected mixed ARM64 and x64 executables. Run the distribution suite with
`python3 -B -m unittest discover -s Tools/Developer/DistributionCheck/tests`.

The next gate is a native editor and runtime build on the new targets,
followed by graphics, packaging and exported-game checks. A release listing
still requires the end-to-end checks above.
