# Two Worlds

Two Worlds is a playable sample licensed under the MIT License; see `../LICENSE`.

A 2D side-view meadow with a house at its far end, and a 3D room inside the house. Run and jump across the meadow, take the coins, walk into the house's door, and the game fades into the 3D room; walk back out through the front door and you come out at the house in the meadow again.

## What it shows

- **A 2D scene and a 3D scene in one game.** `Scenes/Meadow.sagascene` is 2D: sprites, a Box2D world and a camera with a 2D camera setting that follows the player inside its bounds. `Scenes/House.sagascene` is 3D: cubes, a sun and a perspective camera.
- **Doors between scenes.** `Scripts/SceneDoor.cs` calls `World.LoadScene("House", "Front Door")`. The player in the next scene calls `ArriveAtEntry()` in its `OnStart` and starts at the object of that name, so each door leads to the other.
- **Fading.** Each scene has a Scene fade: the screen darkens as the game leaves it and clears as the game arrives.
- **What goes along.** The coin count is a shared value, so it stays from one scene to the next. Each coin remembers that it was taken in a shared value of its own, so it is still gone when you come back.
- **Far layers.** The meadow's sky stays with the view and its far hills move less than the ground, with Parallax.
- **A platformer player.** `Scripts/MeadowRunner.cs` speeds up and slows down smoothly, still jumps a moment after leaving a ledge or when Space is pressed just before landing, and makes a shorter hop when Space is let go early. The Library's 2D Platformer Player is the same script.

## Play it

Press Play in the editor with the meadow open. A and D or the arrow keys run, Space jumps; in the house, W A S D walk. Escape leaves. A gamepad works too. The coin count is written in Saga's output as you take them.

## Files

Source truth is `TwoWorlds.sagaproj`, the two scenes under `Scenes/`, `Input/Input.saga.json` and the scripts under `Scripts/`. The shapes and pictures are the engine's own, so the project has no asset files. `SagaPackage.lock` is written the first time the project is opened and is the only tracked GeneratedState exception. Build products belong under ignored `Build/`.
