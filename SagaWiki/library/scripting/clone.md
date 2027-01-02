# Clone

Choose **Packages → Clone → Add to project** in an offline game. You can
make independent copies, fly a formation of images or leave an echo of
your last move. The original and its copies can use the same C# file or
the same Visual Blocks.

## Six fireflies

On a firefly, put **make 6 clones in a ring of radius 2 in lights** under
**When the game starts**. Under **When I start as a clone**, add
**delete this clone after 3 seconds**. The original stays. Here is a
variation that makes the lights disappear one by one.

```csharp
using SagaEngine.Scripting;

public sealed class Fireflies : SagaBehavior
{
    public override void OnStart()
    {
        Clone.CreateRing(6, 2, "lights");
    }

    public override void OnCloneStart()
    {
        Clone.DeleteAfter(2f + Clone.Slot * 0.4f);
    }
}
```

Use **make one clone of myself** for a single body in the group
`clones`. `Clone.CreateMany(3, "guards")` makes three bodies at the same
position. `Clone.Spawn("Bee", 3, "guards")` uses the object named Bee
as their source. Every copy keeps the children and the body's physics.
Use a ring or move the copies apart before they collide.

The new body's **When I appear** runs before **When I start as a clone**.
The latter takes the place of **When the game starts** for the package
copy and its parts. Put common initialization in **When I appear**.
[Ordinary copies](game-logic.md#copies) keep their usual start event.

## Make a trail, swarm or mirror

Images have no scripts, lights, triggers or colliders. They keep the
drawable parts of the object. Make one group, then change its movement
without creating more images.

```csharp
public override void OnStart()
{
    Clone.Remember(4);
    Clone.Visuals(8, "wings");
    Clone.Trail("wings", 0.25f);
}
```

The eighth image follows two seconds behind. While there is too little
history, it holds the first recorded pose. For a top-down 3D formation,
call `Clone.Ground()` to work in XZ. `Clone.SideView()` switches back to XY.

| Call | Result |
| --- | --- |
| `Clone.Orbit("wings", 2);` | Orbit the owner at a radius of two meters. |
| `Clone.Spiral("wings", 2);` | Spin the images in two arms. |
| `Clone.Wedge("wings", 1);` | Arrange the images in a V, one meter per row. |
| `Clone.LinkColor("wings");` | Match the owner's tint after each update. |
| `Clone.Release("wings");` | Hold the current positions. |
| `Clone.Expire("wings", 3);` | Remove the current members after three game seconds. |
| `Clone.Clear("wings");` | Remove the group immediately. |

Try drawing a heart with your movement. Record four seconds with
`Clone.Remember(4);`, fly the shape, then call
`Clone.Draw("wings", 4, 0.6f);`. The same images glide into place over
0.6 seconds. Spacing follows distance along the path, so slowing down at a
corner will not bunch the images together. They hold the drawing until
you issue another movement command.

For a mirror, make **three** images and call
`Clone.MirrorXY("wings", "Mirror");`. One follows the reflection across
each axis and one follows both. Put the pivot and the owner under the
same parent. The axes pass through the pivot's local position.

## Open a door with your past

Put three plates at least three meters apart. Name their scene ids A,
B and C. Add a Door object and attach this behavior to a moving player.
Bind the two [input actions](input-maps.md) LeaveEcho and Recall. The
behavior works alongside the player's movement code.

```csharp
using SagaEngine.Scripting;

public sealed class ThreePlates : SagaBehavior
{
    private bool open;

    public override void OnStart()
    {
        Clone.Remember(4);
    }

    public override void OnUpdate(float dt)
    {
        if (open) return;
        if (Input.IsPressed("Recall")) Clone.Clear("traces");
        if (Input.IsPressed("LeaveEcho") && Clone.Count("traces") < 2)
            Clone.Loop(4, "traces");
        if (Clone.EchoNear("traces", "A", 1) &&
            Clone.EchoNear("traces", "B", 1) && IsNear("C", 1))
        {
            World.Find("Door").Active = false;
            open = true;
        }
    }
}
```

Stay on A for four seconds and leave an echo. Do the same on B. Walk to C.
Try shorter visits to make timing matter. **If an echo is within** checks
the distance between world positions. Only echoes in the selected group
count. Ordinary images can cross a plate without pressing it.

**Loop** repeats a fixed slice of recorded local position and rotation.
**Reverse** repeats it backwards. **Once** plays it once and removes it.
Each echo has a separate playback cursor. A recorded movement does not
repeat a purchase, send a message or replay input. Enable the interactions
you want explicitly, as with the plates. Recording, playback and lifetimes
use game time and stop during a [pause](time.md).

`Clone.Branch("traces", "bodies");` creates a live copy at the pose of
the newest echo. The echo keeps playing. Give the copy its own behavior
in **When I start as a clone**. To replace the echo and pass control to
the new body in one move, call `Clone.StepInto("traces", "bodies");`
on the original. A refused creation leaves the recording in place.

## Pass control and send signals

Put the input that moves a body inside **if I have control** on the
original and its copies. Ask the original to call
`Clone.TakeNext("bodies");` to cycle through living members and back to
itself. The flag changes on the next script update batch. Use
`Clone.ReturnControl();` to return early. The flag gates the code you
put inside it. Camera follow and other input remain yours to arrange.

`Clone.Send("guards", "blink", 0.1f);` sends a signal down the current
line of living guards. In **When a clone signal arrives**, use **if the
clone signal is blink**. Signals for a member keep their order and it can
receive one per update.

The creator gets **When I make a clone**, **When one of my clones is
removed**, and **When my clone group becomes empty**. Use
`Clone.EventGroup` and `Clone.EventNumber` inside these events. Creation
events announce surviving copies at the creator's next update. A body's
own start event is the place to initialize it.

## Give members different numbers

`Clone.Seed("speed", 3);` gives future members a starting value.
A clone reads it with `Clone.Value("speed")` and changes its own copy
with `Clone.SetValue("speed", 5);`. Each root shares these named numbers
with its own parts. Script fields start fresh. Use `Shared` for a score
that belongs to the whole game.

`Clone.Split("parts", 2, "health", 9);` creates two copies with 5 and 4
health. It leaves the original in place. The group must be empty.
`Clone.Sum("parts", "health")` reads the current total.
`Clone.Gather("parts", "health");` puts that total in `Clone.Collected`
and removes the live bodies in parts.

## More control

Enable **More control** for `clone.lowlevel`. `CloneData.At("guards", 1)`
returns the first slot or an invalid object. Check `IsValid` before using
it. `Read` and `Write` access a member's numbers. `Select` passes control to
one slot. `Remove` deletes one slot. `CloneData.PositionAgo(1)` samples
the owner's local position one second ago.

Group names belong to the behavior that created them. Slots start at one.
`Clone.Number` counts births across a family. `Clone.Source` and
`Clone.Original` give the direct source and the first source.
A clone cannot create another generation until the original calls
`Clone.AllowGenerations(2);` or `Clone.AllowGenerations(3);`.

## Limits

A group request succeeds in full or is refused. Check `Clone.LastError`
after creating a group and `Clone.Last` for the last successful copy.

- Up to 16 new roots per simulation step and 32 active members per family.
- Up to 128 live bodies, 256 images and 16 echoes per scene. Together
  these may use 512 active nodes including children. The scene can issue
  up to 8,192 package nodes over its lifetime.
- Remember up to 12 seconds. An image trail must fit in that time.
- Up to 32 named values and 32 pending signals per member. Names and
  signal text can be up to 64 characters.
- Movement and group timers run while the creating behavior updates.
  Removing the creator releases its images and echoes. Independent bodies
  keep running. A scene change clears clone families and recordings.
