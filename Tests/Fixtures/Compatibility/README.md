<!-- SPDX-License-Identifier: MPL-2.0 -->
# Projects from earlier versions

Each folder holds projects exactly as a Saga version saved them, zipped so no
later change touches them. `ProjectCompatibilityTests` opens every one with
the current editor, refreshes its packages as the editor does when a project
opens (writing a lock for this engine when the saved one pins an earlier
engine's files, or when there is none) and prepares Play.
A failure means a creator's existing project would stop opening or playing
after they update Saga.

When a version is released, freeze its sample projects next to the others:

```sh
v=$(cat VERSION)
mkdir -p Tests/Fixtures/Compatibility/$v
for s in StarterArena EmptyProject; do
  git archive --format=zip -9 --prefix=$s/ \
    -o Tests/Fixtures/Compatibility/$v/$s.zip HEAD:Samples/$s
done
```

Then add them to `_saga_compat_projects` in
`Engine/Source/Editor/EditorAuthoring/CMakeLists.txt`.

Never edit an existing zip. If an old project can no longer be supported on
purpose, delete its folder in the same change that breaks it, and say so in
the changelog.
