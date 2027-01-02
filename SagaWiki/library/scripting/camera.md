# Camera

The Camera package moves the scene's main camera for you. A behavior says
what the camera should do, and Saga works the view out once a frame after
every behavior ran. Add **Camera** from the Packages panel, then use its
blocks or its C#. For video from the player's own device, see [Webcam](webcam.md).

```csharp
using SagaEngine.Scripting;

public sealed class Hero : SagaBehavior
{
    public override void OnStart()
    {
        Camera.ThirdPerson(5, 1);
        Input.LockCursor();
    }

    public override void OnUpdate(float deltaTime)
    {
        Camera.TurnWithInput();
        Camera.WalkWithInput(5, 1.2f);
        if (Received("explosion")) Camera.Shake(0.6f, 0.5f);
    }
}
```

## Blocks

| Block | C# | What it does |
| --- | --- | --- |
| camera: follow me | `Camera.Follow();` | Follows this object smoothly and keeps the angle and distance the camera has in the scene. |
| camera: follow me from 5 meters behind and 2 up | `Camera.ThirdPerson(5, 2);` | Stands behind the object and comes closer when a wall is in the way. |
| camera: see through my eyes at 0.6 meters | `Camera.FirstPerson(0.6f);` | Looks from that height above the object's middle. |
| camera: turn with the mouse at speed 0.15 | `Camera.TurnWithInput(0.15f);` | Turns a third or first person camera. Put it in Every frame. |
| walk where the camera looks at 5 and jump 1.2 | `Camera.WalkWithInput(5, 1.2f);` | Walks with the move keys, up being away from the camera. Put it in Every frame. |
| camera: keep "boss" in view too | `Camera.KeepInView("boss");` | While it follows, looks at the middle and backs away until both fit. |
| camera: stop keeping "boss" in view | `Camera.StopKeepingInView("boss");` | Comes back to what it follows. |
| camera: stop following | `Camera.StopFollowing();` | The camera stays where it is. |
| camera: shake with strength 0.5 for 0.4 seconds | `Camera.Shake(0.5f, 0.4f);` | Shakes the view and fades out. Strength goes from 0 to 1. |
| camera: zoom to 2 times in 0.3 seconds | `Camera.Zoom(2, 0.3f);` | 2 is twice as close and 1 is back to normal. |
| camera: look at "boss" for 2 seconds | `Camera.LookAt("boss", 2);` | Shows that object, then goes back to what the camera did before. |

The way of following stays until you choose another, so it belongs in "When
the game starts". `TurnWithInput` reads an `Axis2D` input named `Look`, and
`WalkWithInput` reads `Move` and `Jump`;
[Game logic](game-logic.md#looking-with-the-mouse) shows how to add `Look`.
Both take other names in C#, as in `Camera.TurnWithInput(0.15f, "Aim")`.

When another object calls `Camera.Follow()`, such as a new copy of a lost
player, the camera goes over to it and keeps the same distance.

## Two players, or a boss

`Camera.KeepInView` keeps more objects on the screen while the camera follows
with `Camera.Follow()`, in 3D and in 2D. In third and first person it waits.

```csharp
public override void OnStart()
{
    Camera.Follow();
    Camera.KeepInView("player-2");
}
```

It takes up to 16 objects, moves over gently as they come and go, and lets go
of an object that is removed from the game. In C#, `Camera.KeepInView(copy)`
and `Camera.LookAt(copy, 2)` also take an object, such as a copy made while
the game runs. The camera goes at most three times as far away. When not
everything fits, what it follows stays in view;
`CameraRig.SetFraming(0.1f, 3)` changes the free share at each side and how
far it goes.

The Kit's players move the camera themselves. To use this package with one,
take the lines that set `view.Position` and `view.Rotation` out of its C#.

## In 2D

A 2D camera never turns, so third and first person follow like
`Camera.Follow()`, and a look slides over to its target. When the scene's
camera has a [Camera 2D](../make/scenes-2d-3d.md#the-2d-camera), its own
smoothing, dead zone, bounds and sharp pixels stay in use; the package only
chooses what it follows, and adds the shake and the zoom. Bounds set with
`CameraRig.SetBounds` take the place of the component's.

## With several players

Each player has their own camera. A call counts only on the machine that runs
the object, so a player's character that calls `Camera.Follow()` is followed
on that player's screen alone. An object the server runs has no screen to
shake.

## More control

The low level, `CameraRig`, sets the camera's numbers. They last until the
scene ends.

| C# | What it does |
| --- | --- |
| `CameraRig.SetSmoothing(0.3f);` | About how long the camera takes to catch up; 0 stays right with the object. |
| `CameraRig.SetDeadZone(1);` | How far the object may move before the camera goes along. |
| `CameraRig.SetFieldOfView(75);` | How much a 3D camera sees up and down; 0 is the scene's own. |
| `CameraRig.SetPitchLimits(-60, 30);` | How far down and up the camera tilts. |
| `CameraRig.SetCollision(false);` | Lets a third person camera pass through walls. |
| `CameraRig.SetCollisionLayers(layers);` | Only bodies on these physics layers bring it closer. |
| `CameraRig.SetBounds(lowest, highest);` | Keeps a 3D camera between two corners, and all of what a 2D camera shows. Change them from room to room. |
| `CameraRig.ClearBounds();` | Takes the bounds away. |
| `CameraRig.SetFraming(0.1f, 3);` | How `Camera.KeepInView` makes room: the free share at each side, and how many times as far it goes. |
| `CameraRig.Turn(90, 0);` | Turns a third or first person camera by degrees. |
| `CameraRig.Yaw`, `Pitch`, `CurrentZoom` | Where the camera looks and how close it is. |

A player who asked for reduced motion sees no shake.
