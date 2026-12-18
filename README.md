# SagaEngine

[![Checks](https://github.com/ardaonly/SagaEngine/actions/workflows/checks.yml/badge.svg?branch=main)](https://github.com/ardaonly/SagaEngine/actions/workflows/checks.yml)
[![Weekly tests](https://github.com/ardaonly/SagaEngine/actions/workflows/tests.yml/badge.svg?event=schedule)](https://ardaonly.github.io/SagaEngine/status.html)

SagaEngine is an active open-source game-engine and authoring-toolchain codebase focused on explicit module ownership, authoritative simulation, project/package contracts, C# source authoring, rendering foundations, editor infrastructure, and evidence-bounded development.

It is not a finished game-engine product, public SDK, production networking stack, or end-to-end editor workflow. See [SagaWiki](SagaWiki/index.html) for the canonical human-facing documentation and [capability boundaries](SagaWiki/library/governance/non-claims.md) before interpreting repository foundations as product completion.

Test results for Windows and Linux, updated every week, are on the [test status page](https://ardaonly.github.io/SagaEngine/status.html).

For a first change, see [Contributing](.github/CONTRIBUTING.md#your-first-contribution).

## Development builds

To try the current state of `main` without building it yourself, download the
newest development build. It is rebuilt after every change to `main` and only
replaced once both platforms build and package cleanly. These are snapshots of
work in progress, not releases: expect missing features and breaking changes.

- [Windows (x64)](https://nightly.link/ardaonly/SagaEngine/workflows/product/main/saga-windows.zip)
- [Linux (x64)](https://nightly.link/ardaonly/SagaEngine/workflows/product/main/saga-linux.zip)

Each build reports `X.Y.Z-dev+<commit>` from `Saga --version`.

## Repository layout

- `Engine/Source/Runtime` — runtime modules with explicit Public, Private, Tests, and CMake ownership.
- `Engine/Source/Editor` — editor core/framework, Qt, authoring, Visual Blocks, scripting, collaboration, and experimental modules.
- `Engine/Source/Programs` — thin program entry points and program-specific integration.
- `Tools` — project, scripting, packaging, licensing, and developer tooling; [Forge](Tools/Experimental/Forge/README.md) is optional and experimental.
- `Tests` — unit, architecture, integration, GPU, contract, support, evidence, and fixture areas.
- `Samples` — sample-owned projects and source.
- `SagaWiki` — canonical current product and architecture documentation.
- `LICENSES` — SPDX license texts and authoritative third-party notices.
- `LICENSING.md` — mixed-license scope and exceptions guide.

The legacy top-level source roots are retired. The current map is in [Repository map](SagaWiki/library/start/repository-map.md), and dependency rules are in [Ownership and dependency direction](SagaWiki/library/architecture/ownership-and-dependencies.md).

## Build

SagaEngine uses Conan for third-party dependencies and CMake for configuration and compilation. Forge is experimental and is not required to build SagaEngine.

### Windows (primary development host)

Prerequisites: Visual Studio 2026 Build Tools with the "Desktop development
with C++" workload plus the *MSVC v143 14.38* toolset, its *ATL* component and
the *Windows 11 SDK (10.0.26100)*; Git, CMake (3.28 or newer), Ninja,
Python 3 with Conan 2, sccache, and the .NET 10 SDK. Qt is supplied by Conan
(qtbase only); a separate Qt installation is not used.

```powershell
git submodule update --init --recursive
scripts\build.ps1
scripts\test.ps1
```

For the quick test suite after building, run `scripts\test.ps1 -L suite-quick`.
The first `conan install` builds Qt and the other dependencies from source and
needs roughly 20 GB of free disk space.

<details>
<summary>Manual Windows build steps</summary>

`scripts\build.ps1` runs exactly these steps, which can also be run by hand:

```powershell
conan install . -pr:a Config/conan/profiles/windows-msvc -s:a build_type=Release -s "&:build_type=RelWithDebInfo" --build=missing -of Build/windows-msvc-14.38
$env:SAGA_ENGINE_VERSION = (Get-Content VERSION -Raw).Trim()
cmake --preset windows-msvc-14.38   # inside the MSVC 14.38 environment (conanvcvars.bat)
cmake --build --preset windows-msvc-14.38
```

</details>

### Linux (secondary platform)

Linux is the second supported build platform; it verifies portability, Linux
packaging and the Qt/XCB product suite with the same Conan and CMake flow.

```sh
git submodule update --init --recursive
conan install . --profile:host=Config/conan/profiles/linux-gcc --build=missing
export SAGA_ENGINE_VERSION="$(tr -d '[:space:]' < VERSION)"
cmake --preset linux-gcc
cmake --build --preset linux-gcc --parallel 2
```

This path expects a GCC-compatible compiler, CMake, Conan 2, Ninja, sccache,
and the host development libraries used by the enabled Linux graphics/window
backends.

The repository's `shell.nix` exists for the manually triggered
[Linux (Nix) build lane](.github/workflows/linux-nix.yml) in GitHub Actions,
which runs these same steps inside it. It is CI infrastructure, not a required
or recommended development environment.

The stable root wrappers are (`scripts\build.ps1` and `scripts\test.ps1` on Windows):

```sh
scripts/build
scripts/test
scripts/verify
scripts/package
scripts/wiki build
scripts/wiki verify
```

The wiki wrapper owns standard-library-only documentation generation and verification. The other wrappers route to CMake, CTest, the owning verification tools, or SagaPackager and contain no product logic.

## Versions and releases

The engine version lives only in the root `VERSION` file. Everyday builds
report `X.Y.Z-dev+<commit>` (`Saga --version`); a build of the matching
`vX.Y.Z` tag reports `X.Y.Z`. User-visible changes go under `[Unreleased]` in
[CHANGELOG.md](CHANGELOG.md). Cutting a release is a manual edit, commit and
tag; pushing the tag builds and publishes the packages. See
[release guide](SagaWiki/library/toolchain/build-package-publish.md#releasing-saga-engine).

## Public tooling direction

The intentionally small public CLI surface is:

- `sagaproject` — `.sagaproj` manifest validation and resolution;
- `sagascript` — C# analysis, compilation, and source-authoring workflows;
- `sagapack` — package/profile inspection and staging.

SagaTools remains the stable dispatcher. Developer checks below `Tools/Developer` are internal unless SagaWiki explicitly promotes them.

Built and packaged Saga runs all three managed tools through one pinned private
`Microsoft.NETCore.App` runtime. Installed Saga does not require a global
`dotnet` or .NET SDK; the wrappers resolve the private host and tool DLLs
relative to the Saga layout.

## Licensing

[LICENSE](LICENSE) is the primary MPL-2.0 license text. [LICENSING.md](LICENSING.md) explains the repository's mixed-license scope and exceptions. [Config/licensing/LICENSE_POLICY.toml](Config/licensing/LICENSE_POLICY.toml) is the machine-readable authority for path-specific licensing. [LICENSES/THIRD_PARTY_NOTICES.md](LICENSES/THIRD_PARTY_NOTICES.md) is the authoritative third-party notice; additional SPDX texts and validation metadata live under `LICENSES/`, `Config/licensing/LICENSE_TEXT_SOURCES.toml`, `.reuse/dep5`, and generated checksums.

Automated GitHub test execution is temporarily disabled while its native test
graph is redesigned. Existing local test and policy commands remain available;
see the [testing roadmap](.github/TESTING_ROADMAP.md) for the repository audit,
required future coverage, and acceptance criteria for restoring CI.

## Documentation

Build and verify [SagaWiki](SagaWiki/index.html), then open it directly:

```sh
scripts/wiki build
scripts/wiki verify
```

No local server, network access, or browser-side Markdown loader is required. Edit the sources under `SagaWiki/library/`; the reader adds search, knowledge-area filters, status boundaries, and historical-source traceability. Historical audits, plans, and reports are not retained as current documentation.
