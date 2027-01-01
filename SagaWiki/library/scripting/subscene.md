# Subscene

Add **Subscene** (`com.saga.subscene`) in **Packages** to play another scene
of your project inside the running one: a game on an arcade machine, a puzzle
in a door, a training ground that runs while the player walks around. Its
blocks are in **Game** and its C# commands are on `Subscene`.

The scene inside is a small game of its own. It has its own objects, physics,
clock and game numbers, so an explosion in there moves nothing out here. The
two scenes reach each other only with the messages and numbers you send.

> **Not shown yet.** The scene inside plays, but it is not drawn, makes no
> sound and gets no keys from the player. Use it for what can be played out of
> sight, and steer it with messages.

## Open a scene and steer it

Every open scene has a name you choose. The other commands use that name.

| Block | C# | What it does |
| --- | --- | --- |
| open the scene "Level2" inside as "arcade" | `Subscene.Open("arcade", "Level2");` | Starts the scene inside this one when the frame is done. A scene already open as "arcade" is closed first. |
| close the scene "arcade" | `Subscene.Close("arcade");` | Ends it. Its objects and numbers are gone. |
| if the scene "arcade" is open | `if (Subscene.IsOpen("arcade")) { }` | False once it is closed or has quit by itself. |
| set the speed of the scene "arcade" to 0.5 times normal | `Subscene.SetSpeed("arcade", 0.5f);` | From 0 to 4. This scene keeps its own speed. |
| pause the scene "arcade" | `Subscene.Pause("arcade");` | Only the scene inside stands still. |
| resume the scene "arcade" | `Subscene.Resume("arcade");` | It goes on at the speed it had. |

The scene is found by the same names as in
[going to another scene](game-logic.md#going-to-another-scene). When it cannot
open, `Open` returns false and the log says why.

## Messages and numbers

| Block | C# | Where |
| --- | --- | --- |
| send "add-coin" into the scene "arcade" | `Subscene.Send("arcade", "add-coin");` | Outside. Behaviors inside get it with `Received("add-coin")`. |
| if the scene "arcade" sends "game-over" | `if (Subscene.Heard("arcade", "game-over")) { }` | Outside. |
| set game number "difficulty" of the scene "arcade" to 3 | `Subscene.SetValue("arcade", "difficulty", 3);` | Outside. Inside it is `Shared.Get("difficulty")`. |
| copy game number "score" of the scene "arcade" into "arcade score" | `Subscene.CopyValue("arcade", "score", "arcade score");` | Outside. `Subscene.GetValue("arcade", "score")` reads it in C#. |
| send "game-over" out of this scene | `Subscene.SendOut("game-over");` | Inside. |
| if this scene plays inside another | `if (Subscene.IsInside()) { }` | Inside. |

Messages and numbers sent right after `Open` are not lost: the numbers are
there before the scene starts, and its behaviors receive the messages in their
first frame. `SendOut` does nothing when the scene is played by itself, so you
can build and try the small game as an ordinary scene.

## An arcade machine

On the machine in the outer scene:

```csharp
using SagaEngine.Scripting;

public sealed class ArcadeMachine : SagaBehavior
{
    public override void OnStart()
    {
        Subscene.Open("arcade", "RacingGame");
        Subscene.SetValue("arcade", "difficulty", 2);
    }

    public override void OnUpdate(float deltaTime)
    {
        if (!Subscene.Heard("arcade", "game-over")) return;
        Subscene.CopyValue("arcade", "score", "arcade score");
        Subscene.Close("arcade");
    }
}
```

In the scene RacingGame:

```csharp
using SagaEngine.Scripting;

public sealed class RaceRules : SagaBehavior
{
    public override void OnUpdate(float deltaTime)
    {
        if (Every(1)) Shared.Change("score", Shared.Get("difficulty"));
        if (Shared.AtLeast("score", 100)) Subscene.SendOut("game-over");
    }
}
```

Copy the numbers you want to keep before you close the scene.

## Good to know

- At most four scenes are open at once, and each costs about as much as
  playing it alone. A scene inside cannot open one of its own.
- It plays on while the outer scene is paused or slowed down with the
  [Time](time.md) package. Pause both when both should stop.
- Inside, `World.LoadScene` and `World.RestartScene` change only the scene
  inside, and quitting the game closes only that scene.
- Going to another scene outside closes every scene inside.
- A scene inside cannot save. [Save & Load](saving-progress.md) belongs to the
  game itself, so copy the number out and save it there.
- `static` fields of your own C# classes are shared by both scenes, as they
  are the same program. Use game numbers for what belongs to one scene.
- In a multiplayer game it plays on the computer that opened it. Other players
  do not see it, and it does not reach the network.
