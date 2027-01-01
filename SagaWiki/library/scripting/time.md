# Time

Add **Time** (`com.saga.time`) in **Packages**. Its blocks appear in
**Control** and its C# commands live on `Clock`. All behaviors in a scene
share the same clock. A new scene or a scene restart starts at normal speed.

## Try slow motion

Under **When the game starts**, add **set game speed to 0.5 times normal**.
Moving platforms, falling objects and sprite animations now take twice as
long. Set the speed to 1 to return to normal.

| Block | C# | Effect |
| --- | --- | --- |
| set game speed to 2 times normal | `Clock.SetSpeed(2);` | Runs twice as fast. Valid speeds range from 0 to 4. |
| freeze the game for 0.2 seconds | `Clock.Freeze(0.2f);` | Holds the action for 0.2 unscaled seconds and returns to the previous speed. |
| pause the game | `Clock.Pause();` | Stops until resumed. Setting speed to 0 does the same. |
| resume the game | `Clock.Resume();` | Ends a pause or freeze at the previous speed. |
| if the game is paused | `if (Clock.IsPaused()) { }` | True during a pause or a freeze. |

For a short impact effect, freeze once when a hit lands. Calling
`Freeze` again starts the wait over. A timed freeze during a manual
pause leaves the game paused. A positive `SetSpeed` ends both waits.

## Pause and resume with P

In **Forever**, put **pause the game** under **when P is pressed**.
Add the event **While the game is paused**. In that event put
**resume the game** under **when P is pressed**. Attach this behavior
to one active object, such as the Game object.

```csharp
using SagaEngine.Scripting;

public sealed class PauseKey : SagaBehavior
{
    public override void OnUpdate(float deltaTime)
    {
        if (Input.IsPressed("P")) Clock.Pause();
    }

    public override void OnPausedUpdate()
    {
        if (Input.IsPressed("P")) Clock.Resume();
    }
}
```

During a pause or freeze, only the pause event runs in place of
`OnUpdate`. It can read controls and change the menu. A key press
handled while paused is consumed before gameplay continues. Named
action callbacks remain active, so guard any that should wait.

## Which clock to use

- `Clock.Speed` reads the current multiplier. It is zero while paused.
- `Time.Elapsed` and `Time.Delta` measure game time on the behavior.
  Physics and scripts still advance in steps of 1/60 game second. At
  half speed there are half as many steps. **Every**, **After**,
  tweens and motion replay follow game time.
- `Clock.RealSeconds` measures unscaled time in the scene, including
  pauses. Like other simulation timers it is sampled in fixed steps
  and subject to the runtime's catch-up limit after long stalls.
- Camera movement and sprite animation follow game speed. Sound,
  screen messages, UI countdowns and scene fades keep their own time.

## Multiplayer

The server controls game speed for everyone. Run clock changes in
the Game object or a server behavior. A player can ask the server
to pause or resume through an [RPC](../multiplayer/multiplayer.md).
Use the pause event for the resume input. A local menu can also open
without pausing the match. Network traffic continues during a pause,
and a player joining late receives the current speed.
