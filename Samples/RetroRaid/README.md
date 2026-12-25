# Retro Raid

Retro Raid is a playable sample licensed under the MIT License; see `../LICENSE`.

A first-person shooter in the old style: walk a maze of rooms, shoot monsters, pick up keys and open the doors they fit, then press the exit switch. It has two episodes. **Bunker** is grey and green. **Rose Hollow** is a pink hollow with soft, fast puffs and tall thorns. The second episode uses the same five scripts as the first; only the scene, the colors and the numbers on each object are new.

## What it shows

- **No shooter engine.** Everything is ordinary Saga C#. The engine knows nothing about guns, health or monsters, and the project adds no package for them.
- **Looking with the mouse.** `Input/Input.saga.json` reads mouse motion into the `Look` action. `Scripts/Raider.cs` turns by it and locks the cursor with `Input.LockCursor()`.
- **Shots are rays.** `World.Raycast` from the camera finds what a shot hits. A monster is found with `hit.Object.Behavior<Monster>()`.
- **One script, many monsters.** `Scripts/Monster.cs` has settings for health, speed, sight, attack range and damage. A short attack range makes a biter, a long one a shooter, and each object sets its own.
- **Doors and keys.** `Scripts/Door.cs` slides up when the raider uses it and has the key it asks for. `Scripts/Pickup.cs` gives health, armor, ammo or a key.
- **Sound.** `Content/Audio/raid.bank.json` names every sound. Scripts play them with `Self.PlaySound("door.open")`, and spatial sounds come from where the object is.
- **Levels.** `Scripts/ExitSwitch.cs` loads the next scene with `World.LoadScene`.

## Play it

Press Play in the editor. Bunker starts first, and its exit switch takes you to Rose Hollow.

Controls (see `Input/Input.saga.json`, explained in the wiki page *Input maps*): the mouse looks around, WASD or the arrow keys move, the left mouse button or Space shoots, E or the right mouse button opens doors and presses switches, Escape leaves. A gamepad works too.

## Make your own episode

Copy a scene, change the colors of the assets it uses, and change the settings of the monsters, pickups and doors in the Inspector. Rose Hollow was made this way.

## Files

Source truth is `RetroRaid.sagaproj`, the two scenes under `Scenes/`, `Input/Input.saga.json`, the scripts under `Scripts/`, the primitive asset sources under `Assets/`, the sounds under `Content/Audio/` and the HUD under `Content/UI/`. `SagaPackage.lock` is the only tracked GeneratedState exception. Build products belong under ignored `Build/`.

## Limits

- Monsters walk straight at the raider and do not find their way around walls.
- Everything is made of boxes; there are no sprites or models.
- The sounds are simple generated tones.
