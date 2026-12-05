# Releasing Saga Engine

Saga has one version number, in the root `VERSION` file (for example
`0.0.11`). Nothing else holds the engine version: CMake, Conan, the
executables and the package metadata all read it from there.

## Development builds and releases

- `VERSION` always names the **next** release being worked on.
- Every normal build is a development build. `Saga --version` prints
  `Saga 0.0.11-dev+1a2b3c4d`, where the part after `+` is the commit.
- A build of a commit tagged exactly `v<VERSION>` is a release build and
  prints `Saga 0.0.11`.

## Day to day

When you change something a user would notice, add one line under
`## [Unreleased]` in `CHANGELOG.md`, in the Added, Changed, Fixed or Removed
group. That is the only bookkeeping.

## Cutting a release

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
   section, builds Windows and Linux, checks `Saga --version`, and publishes
   `SagaSetup-0.0.11.exe`, `Saga-0.0.11-windows-x64.zip` and
   `SAGA-linux-x64-v0.0.11.tar.gz` as a GitHub Release whose notes are that
   changelog section.
6. Start the next version: set `VERSION` to `0.0.12`, commit
   (`chore: start 0.0.12`) and push.

If the workflow fails, nothing is published. Fix the problem on `main`, then
move the tag to the fixed commit (`git tag -f v0.0.11` and
`git push -f origin v0.0.11`) to run it again. Never move a tag after its
release has been published; release a new patch version instead.

## Choosing the next number

- `PATCH` (0.0.11 → 0.0.12): fixes and small additions.
- `MINOR` (0.0.12 → 0.1.0): a notable new capability or a breaking change
  while Saga is still before 1.0.
- `MAJOR` (→ 1.0.0): when Saga promises a stable public surface.

## Known limitation

The built-in distribution packages under `Engine/Distribution/Packages/` and
some editor code still name the engine version (`0.0.11`) directly. Until
they read it from `VERSION`, changing `VERSION` also means updating those
copies; `git grep -n "0\.0\.11"` lists them.
