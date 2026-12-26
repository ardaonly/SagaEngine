<!--
SPDX-FileCopyrightText: 2026 Arda Koyuncu
SPDX-License-Identifier: CC-BY-4.0
-->

# Third-Party Notices

> Status: Reviewed repository-level dependency and notice index.

SagaEngine uses third-party components under their respective upstream
licenses. Third-party software is not relicensed by the SagaEngine repository
license.

This document records reviewed repository dependency boundaries. It does not
replace upstream license texts, copyright notices, package metadata, or
artifact-specific release records.

## Reviewed configuration

The current dependency review is based on:

- SagaEngine version `0.0.11`;
- the `linux-gcc` Conan profile;
- the `RelWithDebInfo` build type;
- Qt configured as a shared library;
- OpenSSL declared as a direct dependency;
- the recursively initialized `Vendor/Diligent` submodule graph.

Conan metadata is used as inventory evidence. Upstream license files and
upstream project terms remain authoritative.

Dependency composition may vary by platform and build profile. Each
distributed artifact must include only the license materials applicable to
components actually shipped with that artifact.

## Runtime and engine dependencies

| Component | Reviewed version | Reported license | Integration |
|---|---:|---|---|
| SDL | 2.30.2 | Zlib | Engine platform and window backend |
| RmlUi | 6.3 | MIT | Runtime UI backend |
| DejaVu Sans | 2.37 | Bitstream Vera font license | StarterArena runtime HUD font payload |
| GLM | 0.9.9.8 | MIT | Header-only graphics mathematics dependency |
| nlohmann/json | 3.11.3 | MIT | Serialization and configuration dependency |
| Microsoft .NET Runtime | 10.0.10 (`linux-x64`) | MIT | Redistributed private host and `Microsoft.NETCore.App` for Saga managed child tools |
| Microsoft.CodeAnalysis.Common | 4.11.0 | MIT | Roslyn compiler assemblies published with SagaScript |
| Microsoft.CodeAnalysis.CSharp | 4.11.0 | MIT | Roslyn C# compiler assemblies published with SagaScript |

Listing a component here does not imply that it is copied into every runtime
distribution.

The Saga Linux distribution pins the Microsoft runtime archive at
`https://builds.dotnet.microsoft.com/dotnet/Runtime/10.0.10/dotnet-runtime-10.0.10-linux-x64.tar.gz`
with SHA-512
`74b2b41ee177fe72da02741d5ba30e8a3c5ead44151d7a72a04ed81a0a933e827f5f8cfcc048ba4e8de5aeb7651953761b7586277d0bcce2e01323ca29ccb813`.
The archive-provided `LICENSE.txt` (SHA-256
`cfc21f5e8bd655ae997eec916138b707b1d290b83272c02a95c9f821b8c87310`)
and `ThirdPartyNotices.txt` (SHA-256
`2dc8f8c5a39401e928b5784ab564eb8b3ceb99ead3df8f260e0cab7e0bbecc7a`)
are copied to `licenses/ThirdParty/dotnet`.

SagaScript's lock-resolved Roslyn packages are
`Microsoft.CodeAnalysis.Common` 4.11.0 (package SHA-256
`717ff180cd15992f81b2eeb7299936a1f8c538ecb59b323e08254463a908f909`)
and `Microsoft.CodeAnalysis.CSharp` 4.11.0 (package SHA-256
`13d8c43a3a7d83f08579cb1ce7f41f44a38f5cc4694b0d137fbf57b1180bf8c9`).
Their upstream package metadata declares MIT and supplies Roslyn third-party
notices; the canonical MIT text is `LICENSES/MIT.txt`.

## Graphics vendor boundary

`Vendor/Diligent/` is a recursively pinned upstream submodule and remains under
its upstream licensing terms.

Projects under `Vendor/Diligent/ThirdParty/` remain under their respective
upstream licenses. SagaEngine must not replace, obscure, or relicense those
terms.

The reviewed Saga graphics SDK installation includes applicable Diligent
license material under `Licenses/ThirdParty/Vendor/Diligent/`.

This installed payload supplements, rather than replaces, license files
retained in the vendor tree.

## Rendering source

| Component | Reviewed version | Reported license | Integration |
|---|---:|---|---|
| SMAA (Subpixel Morphological Antialiasing) | upstream commit `71c806a8` | MIT | Shader source and lookup tables from the `Vendor/SMAA/` submodule, compiled into the renderer |
| XeGTAO (ground truth ambient occlusion) | upstream commit `a5b1686c` | MIT | `XeGTAO.h` and `XeGTAO.hlsli` copied into `Vendor/XeGTAO/`, compiled into the renderer |
| meshoptimizer | 1.3, upstream commit `9e1f07b1` | MIT | Four source files and `meshoptimizer.h` from the `Vendor/meshoptimizer/` submodule, built as the `VendorMeshoptimizer` static library and linked into the engine to make meshes' levels of detail |
| Box2D | 3.2.0, upstream commit `178495ba` | MIT | The `src/` and `include/box2d/` files from the `Vendor/box2d/` submodule, built as the `VendorBox2D` static library and linked into the engine for the physics of 2D scenes |

`Vendor/SMAA/` is a submodule pinned to <https://github.com/iryoku/smaa>,
with the upstream `LICENSE.txt` at its root.
The upstream license states that the notice need not be included in binary
distributions.

`Vendor/XeGTAO/` holds two unmodified files from
<https://github.com/GameTechDev/XeGTAO> (`Source/Rendering/Shaders/`), with
the upstream `LICENSE` beside them and the commit they came from in
`UPSTREAM_COMMIT.txt`. Only the shader code is used; the rest of the upstream
repository is not part of SagaEngine. Because that code is embedded in the
renderer, the license is installed with the development SDK under
`Licenses/ThirdParty/Vendor/XeGTAO/` and with distributions under
`licenses/ThirdParty/XeGTAO/`.

`Vendor/meshoptimizer/` is a submodule pinned to
<https://github.com/zeux/meshoptimizer>, with the upstream `LICENSE.md` at its
root. Only five of its files are built: `src/meshoptimizer.h`,
`allocator.cpp`, `simplifier.cpp`, `vcacheoptimizer.cpp` and
`vfetchoptimizer.cpp`; the rest of the upstream repository is not part of
SagaEngine. Because the code is compiled into the engine, the license is
installed, named `LICENSE`, with the development SDK under
`Licenses/ThirdParty/Vendor/meshoptimizer/` and with distributions under
`licenses/ThirdParty/meshoptimizer/`.

`Vendor/box2d/` is a submodule pinned to the 3.2.0 release of
<https://github.com/erincatto/box2d>, with the upstream `LICENSE` at its root.
Only its `src/` and `include/box2d/` files are built; the upstream samples,
tests, benchmarks and build files are not part of SagaEngine. Because the code
is compiled into the engine, the license is installed with the development SDK
under `Licenses/ThirdParty/Vendor/box2d/` and with distributions under
`licenses/ThirdParty/box2d/`.

## Editor dependencies

| Component | Reviewed version | Reported license | Integration |
|---|---:|---|---|
| Qt | 6.8.3 | LGPL-3.0-only | Shared Editor UI dependency |
| OpenSSL | 3.6.2 | Apache-2.0 | Direct cryptographic dependency |
| nlohmann/json | 3.11.3 | MIT | Serialization and configuration dependency |
| Inter | 4.1 | OFL-1.1 | Editor interface font |
| JetBrains Mono | 2.304 | OFL-1.1 | Editor code font |
| Kenney New Platformer Pack | 1.1 | CC0-1.0 | Selected images in Saga Assets |
| KayKit Prototype Bits | 1.0 | CC0-1.0 | Selected models in Saga Assets |

Reviewed host profiles require `qt/*:shared=True` for the Editor distribution
model.

A release containing Qt must preserve applicable license texts, copyright
notices, attribution notices, and recipient rights.

The Windows release ships unmodified Qt 6.8.3 shared libraries (`bin/Qt6*.dll`
and the plugins under `bin/`) under LGPL-3.0-only. Their license texts and the
notices of the code Qt bundles are in `licenses/ThirdParty/Qt/`. You may
replace those libraries with your own build of a compatible Qt 6.8. The
corresponding Qt source is available from
<https://download.qt.io/archive/qt/6.8/6.8.3/>.

Static Qt distribution is outside the reviewed release configuration and
requires a separate redistribution review.

The editor fonts are unmodified upstream files in `content/editor/fonts/`.
Their license, the SIL Open Font License 1.1, is in
`licenses/ThirdParty/Inter/` and `licenses/ThirdParty/JetBrainsMono/`.

Saga Assets (`content/editor/sagaassets/`) holds Saga-original art under
CC-BY-4.0 and selected Kenney and KayKit files under CC0-1.0. Each upstream
folder keeps its license text in `LICENSE.txt` and its source archive and
changes in `SOURCE.md`.

## Server dependencies

| Component | Reviewed version | Reported license | Integration |
|---|---:|---|---|
| Asio | 1.30.2 | BSL-1.0 | Header-only server networking dependency |

This dependency applies only to server artifacts that actually link or package
it. It is not automatically part of the graphics SDK.

## Sandbox and development UI

| Component | Reviewed version | Reported license | Integration |
|---|---:|---|---|
| Dear ImGui docking branch | 1.91.5-docking | MIT | Sandbox and development UI |

Its notice is required only for artifacts that ship the corresponding compiled
implementation or source.

## Optional profiling

| Component | Reviewed version | Reported license | Integration |
|---|---:|---|---|
| Tracy profiler client | 0.15.0 | BSD-3-Clause | Profiling client, linked only with the Conan option `with_tracy=True` (`SAGA_ENABLE_TRACY`) |

Default builds do not resolve or link Tracy. Its notice is required only for
artifacts built with that option. The Tracy viewer is a separate upstream
program and is not redistributed.

## Test-only dependencies

| Component | Reviewed version | Reported license |
|---|---:|---|
| GoogleTest / GoogleMock | 1.17.0 | BSD-3-Clause |
| RapidCheck | cci.20231215 | BSD-2-Clause |

Test dependencies are not runtime components unless they are actually included
in a distributed artifact.

## Build-only tools

| Component | Reviewed version | Reported license |
|---|---:|---|
| CMake | 3.28.1 | BSD-3-Clause |
| Ninja | 1.12.1 | Apache-2.0 |

Build tools are not runtime components merely because Conan resolves them
during a build.

## Transitive version constraints

The project pins or overrides these transitive versions:

| Component | Reviewed version | Reported license |
|---|---:|---|
| FreeType | 2.13.2 | FTL |
| robin-hood-hashing | 3.11.5 | MIT |
| Wayland | 1.24.0 | MIT |
| xkbcommon | 1.5.0 | MIT |

An override does not prove that a component is redistributed. Actual artifact
composition determines whether its license material must accompany a release.

Transitive dependencies introduced by Qt, SDL, RmlUi, Diligent, or another
component must be reviewed against the actual distribution. The complete Conan
graph must not be copied blindly into every notice bundle.

## Dependency acceptance policy

| License or condition | Default decision |
|---|---|
| MIT, BSD, Zlib, BSL-1.0, and comparable permissive licenses | `allow` after notice and redistribution verification |
| Apache-2.0 | `allow` after NOTICE and patent-term verification |
| MPL-2.0 | `review` |
| LGPL | `review` |
| GPL or AGPL | `explicit-review` |
| Unknown or custom terms | `deny-until-reviewed` |
| Non-commercial restrictions | `deny` |
| Field-of-use restrictions | `deny` |
| Binary-only SDK | `explicit-review` |
| NDA or platform SDK | separate restricted review |

A permissive source license does not by itself resolve codec patents,
royalties, registrations, platform restrictions, export controls, or binary
redistribution conditions.

## Artifact-specific release rule

Before publishing a binary, SDK, installer, archive, container, or package, the
release record must determine:

1. which third-party components are actually included;
2. whether each component is linked statically, dynamically, or used
   header-only;
3. which upstream license texts and notices must accompany the artifact;
4. whether source, relinking, replacement, or reverse-engineering rights
   apply;
5. whether codec, patent, royalty, platform, registration, or export review is
   required;
6. whether system-provided components are redistributed or merely discovered
   at runtime.

A generic repository dependency list must not be copied blindly into every
artifact. The shipped artifact composition is authoritative for its notice
bundle.
