# Building from source

Saga builds on Windows, the main platform, and on Linux. The first build
compiles the third-party libraries and needs about 20 GB of free disk space.

## Get the code

```sh
git clone --recurse-submodules https://github.com/ardaonly/SagaEngine.git
cd SagaEngine
```

If you cloned without `--recurse-submodules`, run
`git submodule update --init --recursive`.

## Windows

Install:

- Visual Studio 2026 Build Tools with **Desktop development with C++**,
  MSVC v143 14.38 and ATL
- Windows 11 SDK 10.0.26100
- CMake 3.28 or newer, and Ninja
- Python 3 and Conan 2
- sccache
- the .NET SDK pinned in `global.json` (10.0.404 today)

Qt comes from Conan. Then, in PowerShell:

```powershell
.\scripts\build.ps1
.\scripts\test.ps1 -L suite-quick
```

The build goes to `Build\windows-msvc-14.38`. Start the editor from its `bin`
folder. `.\scripts\test.ps1` with no arguments runs every test.

## Linux

Install GCC 14, CMake, Conan 2, Ninja, sccache, Python 3, the .NET SDK named in
`global.json`, and the development libraries for your graphics and window
system. Check that `gcc --version` reports 14 before you start.

```sh
conan install . --profile:host=Config/conan/profiles/linux-gcc --build=missing
export SAGA_ENGINE_VERSION="$(tr -d '[:space:]' < VERSION)"
cmake --preset linux-gcc
cmake --build --preset linux-gcc --parallel 2
build/RelWithDebInfo-$SAGA_ENGINE_VERSION/bin/Saga
```

Some distributions package an older .NET 10 SDK, such as 10.0.1xx, which the
build refuses with "A compatible .NET SDK was not found". Install the exact
SDK from Microsoft's .NET download page or with its `dotnet-install` script,
and check it with `dotnet --list-sdks`.

## Packaging

`scripts\package.ps1` makes the Windows portable ZIP and the installer;
`scripts/package` makes the Linux archive. The packaged Saga carries its own
private .NET runtime for the project tools, so it runs on a computer without
.NET.

## When the build fails

- Keep the first error. Later ones are usually caused by it.
- Check `git status`, the submodules and the free disk space.
- `SagaToolchainDoctor` lists the tools Saga expects and which are missing.
- If you suspect a stale build, build into a fresh folder instead of deleting
  parts of the old one.
- A shader kept in a C++ raw string must stay under MSVC's limit of 16380
  bytes per literal. GCC accepts longer ones, so split long shaders into
  `)" R"(` pieces. The hygiene check catches this before the Windows build
  does.

## Your first change

1. Make the change in the module that owns it (see the
   [repository map](repository-map.md)), with a test in its `Tests` folder.
2. Build and run the quick tests: `.\scripts\test.ps1 -L suite-quick`.
3. If a creator would notice the change, add a line to `CHANGELOG.md` under
   `## [Unreleased]`, written for them, not for the code.
4. Sign off your commit (`git commit -s`). See
   [Contributing](../project/contributing.md).
