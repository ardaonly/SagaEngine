# Math

**Math** (`com.saga.math`) is a library: it has no blocks of its own, and
other packages build on it. Add it in **Packages** to call it from C#. A
package that builds on Math brings it along, so a project that has such a
package can use Math too.

The high level module `math.highlevel` has the everyday helpers. The low
level module `math.lowlevel` adds paths through points, stable hashes and
the state of a random stream.

## Smooth movement with easing

An easing curve takes how far something has gone, from 0 to 1, and gives
back how far it should look. Use it to make a door slow down before it
shuts, or a coin bounce when it lands.

```csharp
using SagaEngine.Scripting;

public sealed class Door : SagaBehavior
{
    private float opened;

    public override void OnUpdate(float deltaTime)
    {
        opened = Numbers.MoveTowards(opened, 1f, deltaTime / 0.8f);
        Self.Rotation = new Vector3(0, 90f * Ease.OutBack(opened), 0);
    }
}
```

| Curve | Looks like |
| --- | --- |
| `Ease.Linear` | The same speed all the way. |
| `Ease.InQuad`, `Ease.InCubic`, `Ease.InSine` | Starts slowly and speeds up. |
| `Ease.OutQuad`, `Ease.OutCubic`, `Ease.OutSine` | Starts fast and slows down. |
| `Ease.InOutQuad`, `Ease.InOutCubic`, `Ease.InOutSine`, `Ease.SmoothStep` | Slow at both ends. |
| `Ease.InBack`, `Ease.OutBack`, `Ease.InOutBack` | Pulls back or goes a little past the end. |
| `Ease.OutElastic` | Springs past the end and wobbles into place. |
| `Ease.OutBounce` | Lands and bounces, like a dropped ball. |

Values below 0 count as 0 and values above 1 count as 1.

## Numbers and angles

| C# | Result |
| --- | --- |
| `Numbers.Remap(health, 0, 100, 0, 1)` | 50 health out of 100 is 0.5 on a bar. The result stays inside the new range. |
| `Numbers.Lerp(a, b, t)` and `Numbers.InverseLerp(a, b, value)` | A point between two numbers, and how far a number is between them. |
| `Numbers.MoveTowards(speed, 10, 2 * dt)` | Steps toward a target without going past it. |
| `Numbers.Approach(height, target, 10, dt)` | Follows a moving target smoothly, the same at any frame rate. |
| `Numbers.Wrap(value, 0, 10)`, `Numbers.PingPong(time, 3)` | Goes round like a clock, or back and forth. |
| `Numbers.Snap(x, 0.5f)`, `Numbers.NearlyEqual(a, b)` | Rounds to a grid, and compares numbers that may differ a little. |
| `Angles.Delta(350, 10)` | 20: the short way round, in degrees. |
| `Angles.MoveTowards(yaw, target, 90 * dt)`, `Angles.Lerp(from, to, t)` | Turns the short way. |
| `Angles.ToDirection(yaw)`, `Angles.FromDirection(direction)` | A flat direction for a yaw, and the yaw for a direction. A yaw of 0 faces forward. |

## Random numbers from a seed

Each behavior already has `Random`. A `RandomStream` is one you make
yourself from a seed, so the same seed builds the same level on every
machine and in every run.

```csharp
var world = new RandomStream("forest-3");
var rooms = world.Fork("rooms");
var loot = world.Fork("loot");
int count = rooms.Range(4, 9);
string prize = loot.PickWeighted(new[] { "coin", "gem", "crown" }, new[] { 10f, 3f, 1f });
```

A fork depends only on the seed and its name. Drawing more numbers for
rooms never changes the loot.

| C# | Result |
| --- | --- |
| `Value`, `Range(min, max)`, `Chance(0.25f)` | A number from 0 to 1, a number or whole number in a range, or true a quarter of the time. |
| `Pick(items)`, `PickWeighted(items, weights)` | One item. A weight of 3 comes three times as often as a weight of 1; a weight of 0 never comes. |
| `Shuffle(list)` | Puts a list in a random order. |
| `InsideCircle(5)`, `OnSphere(2)` | A point on the ground within 5 meters, or on a ball of radius 2, spread evenly. |
| `State` (low level) | Where the stream is now. Save it to carry on later from the same place. |

## Smooth noise

Noise gives numbers from -1 to 1 that change gently from place to place,
for hills, clouds, a flickering torch or a camera that drifts.

```csharp
float ground = Noise.Fractal(x * 0.05f, z * 0.05f) * 4f;
float flicker = 1f + 0.2f * Noise.Perlin(Time.Elapsed * 3f);
```

`Noise.Perlin` takes one, two or three numbers. `Noise.Fractal` adds finer
layers for a natural look; four suit most maps. For a second map that
looks different, make a `NoiseField` with its own seed (low level):
`new NoiseField(7).Fractal(x, y)`. Its `Fractal` also takes how much finer
and fainter each layer is.

## Paths and curves (low level)

A `Spline` is a smooth path through every point you give it, for a rail,
a patrol route or a camera fly-through.

```csharp
var route = new Spline(new[] { new Vector3(0, 0, 0), new Vector3(8, 0, 0), new Vector3(8, 0, 6) }, closed: true);
traveled += 3f * deltaTime;
Self.Position = route.PointAtDistance(traveled);
Self.Rotation = new Vector3(0, Angles.FromDirection(route.DirectionAtDistance(traveled)), 0);
```

`Length` is the path's length in meters. A closed path joins its end to its
start, so `PointAtDistance` goes round again. `Point(t)` takes how far along
the path, from 0 to 1. `Bezier.Point` and `Bezier.Tangent` give a curve
shaped by control points, and `Spline.CatmullRom` the curve between two
points.

## Hashes (low level)

`Hash.Of(x, y)` turns a grid cell into a number that is always the same,
so each tile can decide something, such as whether it has grass, without
being stored. `Hash.Unit(x, y)` gives a number from 0 to 1 for a cell, and
`Hash.Of("name")` hashes text. Add a seed as one more number for a
different pattern.
