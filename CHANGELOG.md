# Changelog

All notable changes to Saga Engine are recorded here, newest first.
The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/)
and versions follow `MAJOR.MINOR.PATCH` from the root `VERSION` file.
See [RELEASING.md](RELEASING.md) for how a release is cut.

Write each entry for someone using Saga, not for the code: what changed for
them, in one line. Group entries under Added, Changed, Fixed or Removed.

## [Unreleased]

### Added

- New home screen: a sidebar with Projects, Learn and Settings, template
  cards, a depth choice (Quick, Balanced, Full Control) and recent projects.
- New project window: name, location (default `Documents\Saga Projects`) and
  template in one step, with the problem shown before you create.
- The editor bundles its fonts (Inter, JetBrains Mono), so it looks the
  same on every machine.
- Saga has its own logo and application icon, and its own icon set: tools
  in one color, objects in the hierarchy colored by kind (camera, light,
  part, script, spawn point).
- Empty project template: a ground, a light, a camera and a player start.
- Unsaved changes show as a dot in the window title, and closing asks
  "Save changes?" with Save, Don't save and Cancel.
- If Saga closes before you save, it offers your unsaved changes back the
  next time you open the project.
- Saga remembers where the camera was in each project.
- A project with no scripts, input map or UI plays: the Empty template can
  press Play right after it is created.
- Hierarchy: right-click to create, duplicate (Ctrl+D), delete (Delete) or
  move an object to the top level, and drag to change its parent. Each edit
  can be undone.
- Inspector edits position, rotation in degrees and scale, one value at a
  time.
- The selected object has move (W), rotate (E) and scale (R) handles in the
  viewport. Hold Ctrl to snap to the grid, press Esc to cancel; a drag is one
  undo step.

### Changed

- New flat light and dark editor theme. By default Saga follows the system's
  light or dark setting and falls back to light when it cannot tell.
- Panel titles, the toolbar and Play follow the new style; Play is the one
  primary button.

### Removed

- The Light, Dark, Midnight, Nord and Solarized Dark themes. A saved choice
  moves to the new light or dark theme.
- Arena Rush is no longer a new-project template and is not installed. It
  stays in the repository under `Samples/ArenaRush`.

### Fixed

- On Windows, Play from the editor now finds `SagaRuntime.exe` and starts the
  game window instead of reporting the runtime as unavailable or crashing.
- Stopping an ordinary Play session no longer reports it as failed.
- Flat ground planes face up, so the Empty template's ground shows in the
  editor and in the game.
- Rotations read back as the same angles they were set with.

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
