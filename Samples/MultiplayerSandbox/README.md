# MultiplayerSandbox

MultiplayerSandbox is licensed under the MIT License; see `../LICENSE`.

A small yard for two or more players, written in plain C#. Open it in the
editor and press Play, or pick Play > Server + 2 Players to try it with two
windows.

- Every player gets their own Explorer from the Player Template, at one of the
  two player starts. W A S D or the arrow keys walk, Space jumps, and the
  camera follows your own explorer.
- A gold key waits in a corner of the yard. The first explorer to touch it
  takes it for everyone: the game number `sandbox.key` changes on every
  player's machine, the key disappears and the door in the middle wall slides
  up.
- Past the door is the far side of the yard, marked in green.

## Files

- `Scenes/Sandbox.sagascene`: the yard, its walls, the door, the key, two
  player starts and the Explorer in the Player Template.
- `Scripts/Explorer.cs`, `Scripts/SandboxKey.cs`, `Scripts/SandboxDoor.cs`:
  the behaviors.
- `Input/Input.saga.json`: the Move and Jump controls.
- `Source/Headless`: the small headless check that the repository tests build
  as `MultiplayerSandboxHeadless`. It reads this project's id and is not part
  of the game.
