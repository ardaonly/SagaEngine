# Changelog

All notable changes to Saga Engine are recorded here, newest first.
The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/)
and versions follow `MAJOR.MINOR.PATCH` from the root `VERSION` file.
See [RELEASING.md](RELEASING.md) for how a release is cut.

Write each entry for someone using Saga, not for the code: what changed for
them, in one line. Group entries under Added, Changed, Fixed or Removed.

## [Unreleased]

## [0.0.11] - 2026-12-05

### Added

- Windows is the primary development platform: `scripts\build.ps1` and
  `scripts\test.ps1` build and test with MSVC 14.38, Conan and CMake.
- `Saga --version` prints the build version. Development builds show
  `X.Y.Z-dev+<commit>`; builds of a release tag show `X.Y.Z`.
- Release workflow: pushing a `vX.Y.Z` tag that matches `VERSION` builds the
  Windows and Linux packages and publishes them as a GitHub Release.
- Windows installer (`SagaSetup-X.Y.Z.exe`) and portable zip, built by
  `scripts\package.ps1`: per-user install without administrator rights, Start
  menu entry, optional desktop shortcut, `.sagaproj` file association and an
  uninstaller. Nothing else needs to be installed to run Saga.

### Changed

- The NixOS environment (`shell.nix`) is used only by the Linux CI lane;
  Linux is a secondary platform built with plain Conan and CMake.
- The build version is read from a generated header instead of compile
  definitions, so a new commit no longer rebuilds the whole engine.

### Fixed

- MSVC build errors in the editor, renderer and test code.
- Saga opens projects, runs Play and builds on Windows: it finds its tools and
  the runtime, package locks match the ones made on Linux, deep project folders
  no longer exceed the 260 character path limit, and non-ASCII text in scripts
  is no longer corrupted.
- A project that cannot be opened now shows why instead of failing silently.
