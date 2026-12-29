# Releasing Saga

Saga has one version number, in the root `VERSION` file (for example
`0.0.12`). Nothing else holds the engine version: CMake, Conan, the programs
and the package metadata all read it from there.

## Development builds and releases

- `VERSION` always names the **next** release being worked on.
- Every normal build is a development build. `Saga --version` prints
  `Saga 0.0.12-dev+1a2b3c4d`, where the part after `+` is the commit.
- A build of a commit tagged exactly `v<VERSION>` is a release build and
  prints `Saga 0.0.12`.

## Day to day

When you change something a creator would notice, add one line under
`## [Unreleased]` in `CHANGELOG.md`, in the Added, Changed, Fixed or Removed
group. Write it for someone using Saga: what changed for them, in plain
words. That is the only bookkeeping.

## Cutting a release

Example: releasing `0.0.12`.

1. Make sure `main` builds, `scripts\test.ps1` passes, and the installer from
   `scripts\package.ps1` installs and starts Saga.
2. In `CHANGELOG.md`, rename `## [Unreleased]` to `## [0.0.12] - 2027-01-10`
   (today's date) and add a new empty `## [Unreleased]` above it.
3. Check that `VERSION` contains `0.0.12`.
4. Commit and tag:

   ```powershell
   git commit -am "chore(release): 0.0.12"
   git tag v0.0.12
   git push origin main v0.0.12
   ```

5. Pushing the tag starts the **Release** workflow. It checks that the tag
   matches `VERSION` and that `CHANGELOG.md` has a `## [0.0.12]` section,
   builds Windows and Linux, checks `Saga --version`, runs the Windows package
   tests, and publishes `SagaSetup-0.0.12.exe`,
   `Saga-0.0.12-windows-x64.zip` and `SAGA-linux-x64-v0.0.12.tar.gz` as a
   GitHub Release whose notes are that changelog section.
6. Start the next version: set `VERSION` to `0.0.13`, commit
   (`chore: start 0.0.13`) and push.

If the workflow fails, nothing is published. Fix the problem on `main`, then
move the tag to the fixed commit (`git tag -f v0.0.12` and
`git push -f origin v0.0.12`) to run it again. Never move a tag after its
release has been published; release a new patch version instead.

## Trying a package yourself

The Windows package tests can run on your own computer, for example on a
package from `scripts\package.ps1 -ZipOnly`:

```powershell
python Tools\Developer\CI\windows_package_test.py start --package dist
```

Visual Studio and .NET are hidden from the programs under test, as on a
player's computer.

## Preview channel

`Config/ReleaseChannel.txt` holds one line: `Pre-Alpha 1`, `Alpha 1`,
`Beta 1`, `RC 1` and so on for a numbered preview, or `Stable`. A preview
shows a one-time notice and a badge in the editor; `Stable` turns both off.
The Release workflow marks a numbered preview as a GitHub pre-release and
includes the channel in its title, for example **Saga 0.1.0 — Pre-Alpha 1**.
`Stable` publishes a regular release. The channel leaves `Saga --version`,
package names, tags and exported games unchanged.

## Choosing the next number

- `PATCH` (0.0.12 to 0.0.13): fixes and small additions.
- `MINOR` (0.0.13 to 0.1.0): a notable new capability, or a breaking change
  while Saga is before 1.0.
- `MAJOR` (to 1.0.0): when Saga promises a stable public API.

## Package compatibility

`PackageCompatibility.RuntimeVersion` tracks the package and managed API
contract separately. A product version bump alone leaves it unchanged.
For a breaking change, update the bridge assembly version and package
descriptors together and verify the sample locks.
