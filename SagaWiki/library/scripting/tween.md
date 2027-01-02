# Tween

Choose **Packages → Tween → Add to project**. The module `tween.highlevel`
adds blocks to **Motion** and **Looks**. A tween changes a value over a
given number of seconds. Start it once. Saga advances it as the game runs.

## Make a moving platform

Put these blocks under **When the game starts** on the platform.

1. **Glide by** x 0, y 5, z 0 in 2 seconds.
2. **Smooth the start and end of the last tween**.
3. **Bring the last tween back to its start**.
4. **Repeat the last tween forever**.

The platform rises five meters in two seconds and comes back in another
two. The three modifier blocks affect the last tween this behavior started.
In C# you can write the same movement in one line.

```csharp
using SagaEngine.Scripting;

public sealed class Lift : SagaBehavior
{
    public override void OnStart()
    {
        Tween.MoveBy(0, 5, 0, 2).Ease(TweenEase.InOut).PingPong().Loop();
    }
}
```

Starting a new movement every frame keeps restarting its clock. To open a
door, start its tween once when the switch is pressed. To spin a coin,
start a repeating turn once in `OnStart`.

## Choose what changes

| Call | Effect |
| --- | --- |
| `Tween.MoveTo(0, 5, 0, 2)` | Reach local position (0, 5, 0) in two seconds. |
| `Tween.MoveBy(0, 5, 0, 2)` | Move five meters up from the current local position. |
| `Tween.RotateTo(0, 90, 0, 1)` | Turn to a local orientation in degrees along the shortest arc. |
| `Tween.RotateBy(0, 360, 0, 2).Loop()` | Spin a full turn around local Y every two seconds. For a 2D spin use Z. |
| `Tween.ScaleTo(2, 2, 1, 0.5f)` | Reach the given scale multipliers in half a second. |
| `Tween.FadeOut(1)` | Take the tint's opacity to zero over one second. |
| `Tween.FadeIn(1)` | Take opacity to one over one second. |
| `Tween.FadeTo(0.5f, 1)` | Settle at half opacity. The value is clamped to 0 through 1. |

Fades preserve the tint's red, green and blue values. Use a sprite or a
material that blends alpha to see partial opacity. At zero opacity the
object is still active and its collider still works. Movement writes the
transform directly. Use physics for movement that needs collision response.

This behavior can move, turn, scale and fade its object at the same time.
A second movement replaces the first at the current position. The turn,
scale and fade continue. Keep one behavior in charge of each property.

## Control playback

```csharp
var turn = Tween.RotateBy(0, 90, 0, 1).Ease(TweenEase.Out).PingPong().Loop(3);
```

- The default speed is constant. `TweenEase.In` starts slowly, `TweenEase.Out` ends
  slowly and `TweenEase.InOut` does both.
- `PingPong()` adds a return trip. `Loop(3)` plays three cycles in total,
  so the example takes six seconds. `Loop()` repeats until stopped.
- Keep the returned handle in a field to call `Pause()`, `Resume()` or
  `Stop()` later. Stopping leaves the value where it was. `IsComplete`
  is true only for a tween that reached its end naturally.
- `Tween.PauseAll()`, `Tween.ResumeAll()` and `Tween.StopAll()` control
  this behavior's tweens. `Tween.IsPlaying()` checks whether any is running.
- A zero duration applies the destination immediately. A negative duration
  or a non-finite input leaves existing animations alone.

## Animate a health bar

With the [UI package](game-logic.md#the-ui-package), read a number tween
in `OnUpdate` to draw the bar. Each number has its own handle. Here the
bar starts full and drops to 35 percent over half a second.

```csharp
using SagaEngine.Scripting;

public sealed class HealthBar : SagaBehavior
{
    private TweenHandle health = null!;

    public override void OnStart()
    {
        health = Tween.Number(100, 35, 0.5f).Ease(TweenEase.Out);
    }

    public override void OnUpdate(float deltaTime)
    {
        Ui.ShowBar("Health", health.Value);
    }
}
```

The first step runs before the next update. While the game is paused the
tween gets no game time. Destroying the behavior stops its tweens.
