# Animation

Add **Animation** (`com.saga.animation`) in **Packages** to bring a character
to life: play the animations its model came with, change softly from one to
the next and know when one has ended. Its blocks are in **Looks** and its C#
commands are on `Animation`.

## Bring in a character

Open a 3D scene and drop a `.glb` file with a skinned, animated character on
it, as you would [any model](../make/models-and-pictures.md#your-own-3d-models).
It comes in as one object with its models under it and plays its first
animation, or the one with "idle" in its name.

Select the character. The **Inspector** shows its animation:

| Setting | What it does |
| --- | --- |
| Plays | The animation it starts with and goes back to. |
| Animations | Every animation of the model. On: it repeats. Off: it plays once. |
| Speed | How fast all of them run. 1 is as made. |
| Change seconds | How long it takes to go from one to another. 0 changes at once. |

Below them you can look at each animation on the character's joints before you
play the scene.

## Play animations

Put the behavior on the character, or on the object it stands under, such as
your player. It moves the nearest character from there down.

| Block | C# | What it does |
| --- | --- | --- |
| play animation "Run" at 1 times speed | `Animation.Play("Run");` | Plays until you play another. One that does not repeat rests on its last pose, as in falling down. |
| play animation "Attack" once at 1 times speed | `Animation.PlayOnce("Attack");` | Plays it over whatever the character does, then goes back to that. |
| change to animation "Run" in 0.5 seconds | `Animation.BlendTo("Run", 0.5f);` | As Play, with its own time for the change, up to 5 seconds. |
| go back to the first animation | `Animation.Stop();` | The one chosen in the Inspector. |
| pause the animation, resume the animation | `Animation.Pause();` `Animation.Resume();` | Holds still in the pose it has. |
| set animation speed to 1 times normal | `Animation.SetSpeed(0.5f);` | For every animation, from 0 to 10. |
| if animation "Run" plays now | `if (Animation.IsPlaying("Run")) { }` | False once one that does not repeat is over. |
| if animation "Attack" has ended | `if (Animation.Ended("Attack")) { }` | True once each time it ends. |
| if the animation is 50 percent over | `if (Animation.IsPast(50)) { }` | For the moment a sword lands. `Animation.Progress()` gives 0 to 1. |

Click the name in a block to pick from a list. Each animation plays there on
your own character.

## Run, stand and attack

`Play` and `PlayOnce` may be called every frame: asking for what already plays
changes nothing but its speed. While `PlayOnce` is on, `Play` says what comes
after it, so an attack is not cut short by the walking below.

```csharp
using SagaEngine.Scripting;

public sealed class Hero : SagaBehavior
{
    private Vector3 last;

    public override void OnUpdate(float deltaTime)
    {
        var now = Self.Position;
        var moving = (now - last).Length > 0.5f * deltaTime;
        last = now;

        Animation.Play(moving ? "Run" : "Idle");
        if (Input.IsPressed("Attack")) Animation.PlayOnce("Attack");
        if (Animation.Ended("Attack")) Log.Info("Ready for the next one.");
    }
}
```

`PlayAnimation`, `StopAnimation` and `IsPlayingAnimation` of
[Game basics](game-logic.md) work on characters too, also on another object:
`World.Find("guard").PlayAnimation("Wave")`.

## What a model needs

- One `.glb` file, up to 32 MiB, that holds the character and its animations.
  In Blender choose **glTF Binary** and keep **Skinning** and **Animation** on.
- At most 128 joints and 256 animations. Each vertex follows its four
  strongest joints.
- Meshes that hang on a joint, such as a helmet, move with it.

## Good to know

- It is for 3D scenes. A 2D sprite plays its pictures with a Sprite animation.
- An animation moves the joints, not the object. A walk that moves forward in
  the file walks away from its object and jumps back when it repeats, so
  export it walking on the spot and move the object yourself.
- Animations follow the speed of the [game](time.md). A hidden character
  stands still.
- Animations from another file, two animations at once, such as waving while
  running, and animations that follow the object's speed by themselves are not
  there yet.
- In a multiplayer game each computer plays its own. Play the animation in a
  behavior that runs for every player to show it to all of them.
- A headless server plays none, so `IsPlaying` and `Ended` are false there.
