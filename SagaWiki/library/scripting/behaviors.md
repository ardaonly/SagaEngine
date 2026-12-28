# Behaviors in C#

A behavior is a C# class that you attach to an object. It is the one place a
game rule lives: the Blocks tab reads it, Values tunes it, and the game runs
it. C# is Saga's only scripting language.

## A first behavior

Select an object, choose **Add Component > New Behavior…** in Properties and
type a name such as `spinner`. Saga writes `Scripts/Spinner.cs` from a short
template, attaches it to the object and opens it in the Code Box. Fill it in
like this:

```csharp
using SagaEngine.Scripting;

public sealed class Spinner : SagaBehavior
{
    [SagaSetting("degrees/s", Min = 0, Max = 720)]
    public float Speed = 90;

    public override void OnStart()
    {
        Self.Color = Color.Gold;
    }

    public override void OnUpdate(float deltaTime)
    {
        Self.Rotate(0, Speed * deltaTime, 0);
    }
}
```

The class name is the behavior's name in the scene: `Spinner` here. Renaming
the class renames the behavior, so scenes that used the old name report a
missing behavior until you attach it again. If a behavior must keep its name
when the class is renamed, give it `[SagaBehaviorModule("...")]`.

**+ New script** under the blocks gives the selected object another script
without asking for a name. An object can run several behaviors, each in its
own section in Properties; the same behavior twice on one object is refused.

## Events

Override the events you need. Each one has a block of its own.

| C# | Block | When it runs |
| --- | --- | --- |
| `OnCreate()` | When I appear | As soon as the object exists. |
| `OnStart()` | When the game starts | Once, before the first update. |
| `OnUpdate(float deltaTime)` | Forever | Every frame. `deltaTime` is the frame's length in seconds. |
| `OnTouch(GameObject other)` | When I touch something | Once when this object starts touching another. |
| `OnTouchEnd(GameObject other)` | When I stop touching something | Once when they stop touching. |
| `OnClick()` | When I am clicked | Once per left click on this object. |
| `OnPlayerJoined(Player player)` | | When someone joins. Offline it runs once, for you. |
| `OnPlayerLeft(Player player)` | | When someone leaves. |
| `OnDestroy()` | When I am removed | Once, when the object goes away. |

A method marked `[SagaAction("Jump")]` runs when the input action `Jump`
happens and shows as "When Jump happens".

## What a behavior can reach

Inside a behavior these are ready to use, with no setup:

| Name | What it is |
| --- | --- |
| `Self` | The object this behavior is on: `Position`, `Rotate`, `Move`, `Color`, `Visible`, `Destroy()`, `PlaySound`, `PlayAnimation` and more. |
| `World` | The scene: `Find("door")`, `Spawn("coin")`, `Clone`, `Raycast`, `Query<T>()`, `LoadScene`. |
| `Time` | `Time.Delta` and `Time.Elapsed`, in seconds of game time. |
| `Input` | Actions from the [input map](input-maps.md): `IsPressed`, `IsHeld`, `Vector`, `Clicked`. |
| `Physics` | Bodies and characters: `Jump`, `IsOnGround`, `Freeze`, `Explode`. |
| `Shared` | Numbers the whole game shares, such as the score. |
| `Sound` | Sounds without a place, such as music. |
| `Game` | Players and the network role: `Players`, `LocalPlayer`, `IsServer`. |
| `Random` | Random numbers that repeat the same way for the same object on every run. |
| `Log` | `Log.Info`, `Log.Warn` and `Log.Error`, shown in the Play log. |

Rotations are in degrees. Calls never throw: an object that is not there, or
a sound that is misspelled, does nothing and is reported once in the log.

```csharp
Self.Position += Vector3.Up * Time.Delta;
Self.Rotate(0, 90, 0);
Self.Color = Color.Gold;
var door = World.Find("door");
if (Input.IsPressed("Interact")) door.Visible = !door.Visible;
```

Saga reads each behavior's code to work out what it touches (input,
physics, sound, other objects named in text) and gives it that access. You do
not list permissions by hand.

## Settings

A public field marked `[SagaSetting]` becomes a setting: Values and
Properties show it with its unit and a slider, and each object can keep its
own value. The value written in the code is the default.

```csharp
[SagaSetting("m", Min = 0, Max = 10)]
public float OpeningDistance = 3;
```

Settings can be `float`, `double`, `int` or `string`.

## High level and low level

Saga's C# comes in two levels, and you can mix them in one file.

- **High level** is the everyday surface shown above: properties and calls
  that read like a sentence and never fail loudly. Blocks show these first.
- **Low level** gives the exact engine call: many objects in one call, raw
  network messages, and `Try...` methods that report failure. Reach it
  through `Bodies`, `Net` and the `Try` methods on `Self`.

A **system** is one behavior that works on many objects. Derive from
`SagaSystem`, attach it once, and query the objects you want:

```csharp
public sealed class CoinSpinner : SagaSystem
{
    public override void OnUpdate(float deltaTime)
    {
        var coins = World.Query<Coin>();
        var positions = coins.Positions();
        for (var i = 0; i < positions.Length; i++)
            positions[i] += Vector3.Up * MathF.Sin(Time.Elapsed + i) * deltaTime;
        coins.SetPositions(positions);
    }
}
```

`World.Query<Coin>()` lists every object with the `Coin` behavior in creation
order, and `Positions()` and `SetPositions()` read and write all of them in
one engine call. Moving a thousand objects this way is about twice as fast as
each object moving itself.

All behaviors update in one call per frame, and the everyday calls (position,
state, input, settings) create no garbage for the C# garbage collector.

## The API cheatsheet

`Tools/Developer/ScriptApi/script_api_cheatsheet.py` reads the engine's C#
API and writes a cheatsheet of everything a behavior can use, split into high
and low level, with a short description and a line of real code for each
member:

```sh
python3 Tools/Developer/ScriptApi/script_api_cheatsheet.py --out cheatsheet
```

It writes `cheatsheet.md`, `cheatsheet.json` and `cheatsheet.html`, a single
page with a search box and an All, High level and Low level switch. Run it
again after the API changes.

## When the code does not compile

Play saves, analyzes and compiles the project first. When that fails, the
status bar names the first problem with its file and line, Problems lists all
of them, and Saga opens the line that needs fixing. Compiler messages are in
English on every Windows display language.
