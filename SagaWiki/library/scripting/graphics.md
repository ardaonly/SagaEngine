# Graphics

The Graphics package changes how a 3D scene looks while the game runs: its sky,
ambient light, fog, exposure, colors, glow, lens and focus. It can give each
place a look of its own, change the surface of a single object, let lamps cast
shadows, give a room its own reflections and bounced light, throw out particles
and leave marks, and it holds the choices of a settings menu. Add **Graphics** from the Packages panel, then use its blocks or its C#.

Every scene keeps [the look it has](../make/graphics.md#the-default-look) until
something asks for a change, and only what was asked for changes. 2D scenes
keep the exact colors of their pictures, so only the player's settings work
there.

## Blocks

| Block | C# | What it does |
| --- | --- | --- |
| fill the scene with Gray fog, seeing 40 meters, over 1 seconds | `Graphics.SetFog(Color.Gray, 40, 1);` | Things further away disappear. |
| clear the fog away over 1 seconds | `Graphics.RemoveFog(1);` | Also the light haze every scene has far away. |
| color the sky Blue above and White at the horizon over 1 seconds | `Graphics.SetSky(Color.Blue, Color.White, 1);` | Fog without a color of its own takes the horizon's. |
| light the shade in White at 100 percent over 1 seconds | `Graphics.SetAmbientLight(Color.White, 100, 1);` | The light that reaches everything. 0 leaves the shade black. |
| make the picture 1 stops brighter over 1 seconds | `Graphics.SetExposure(1, 1);` | Each stop is twice as much light; below 0 is darker. |
| set the color temperature to 6500 kelvin over 1 seconds | `Graphics.SetTemperature(6500, 1);` | More is warmer, less is cooler. |
| set the color strength to 100 percent over 1 seconds | `Graphics.SetSaturation(100, 1);` | Also `SetContrast`, `SetBloom` (glow), `SetVignette` (dark corners) and `SetMotionBlur`. |
| go back to the scene's own look over 1 seconds | `Graphics.Clear(1);` | Ends every change above. |
| focus the camera on "boss" with the lens at f/2.8 over 0.5 seconds | `Graphics.FocusOn("boss", 2.8f, 0.5f);` | Blurs what is nearer or further away. A smaller f blurs more. |
| stop focusing over 0.5 seconds | `Graphics.StopFocus(0.5f);` | Everything is sharp again. |
| glow Red with strength 4 over 0.3 seconds | `Graphics.Glow(Color.Red, 4, 0.3f);` | Only this object gives off light. |
| stop glowing over 0.3 seconds | `Graphics.StopGlowing(0.3f);` | It looks as its material again. |
| make me 100 percent metal over 0 seconds | `Graphics.SetMetal(100, 0);` | Also `SetRoughness` (0 is a mirror) and `SetVarnish` (a clear coat). |
| go back to my own surface over 0.3 seconds | `Graphics.ResetSurface(0.3f);` | Ends the glow and every change to the surface. |
| my lamp casts shadows: on | `Graphics.CastShadows(true);` | For a point or spot light. |
| give the place I fill its own reflections | `Graphics.ReflectMyPlace();` | Also `LightMyPlace` for indirect light. See [rooms](#reflections-and-indirect-light). |
| take reflections and indirect light from the place I fill | `Graphics.ClearMyPlace();` | The sky lights it again. |
| draw reflections and indirect light again | `Graphics.RefreshLight();` | After things moved, such as a door that opened. |
| give off 30 Gray particles a second, 0.2 meters big and 1 meters a second fast | `Graphics.StartParticles(Color.Gray, 30, 0.2f, 1);` | Use it once. They fly up and fade out. |
| stop giving off particles | `Graphics.StopParticles();` | The ones that fly live on for a moment. |
| burst into 40 Gold particles, 0.15 meters big and 4 meters a second fast | `Graphics.BurstParticles(Color.Gold, 40, 0.15f, 4);` | To all sides at once, also right before the object is destroyed. |
| leave a Black mark 1 meters wide under me for 10 seconds | `Graphics.LeaveMark(Color.Black, 1, 10);` | A round spot on the ground. 0 seconds leaves it. |
| wipe all marks away over 1 seconds | `Graphics.ClearDecals(1);` | Every mark and decal. |
| set the graphics quality to high | `Graphics.UseHighQuality();` | Also low, medium, ultra and what fits this computer. |
| draw the scene at 100 percent of the screen's size | `Graphics.SetRenderScale(100);` | 50 to 100. Less is faster. |
| wait for the screen between frames: on | `Graphics.SetVSync(true);` | On, the picture never tears. |
| fill the whole screen: on | `Graphics.SetFullscreen(true);` | Off shows a window. |

## Profiles

A `GraphicsProfile` is a whole look in one value. Set what you need; the rest
stays as the scene has it.

```csharp
using SagaEngine.Scripting;

public sealed class DayAndNight : SagaBehavior
{
    private static readonly GraphicsProfile Day = new()
    {
        Sky = { Top = new Color(0.1f, 0.3f, 0.8f), Horizon = new Color(0.7f, 0.8f, 0.9f) },
    };

    private static readonly GraphicsProfile Night = new()
    {
        Sky = { Top = new Color(0.01f, 0.01f, 0.03f), Horizon = new Color(0.03f, 0.04f, 0.08f), SunSize = 0 },
        Ambient = { Strength = 0.2f },
        Exposure = { Compensation = -2 },
        Color = { Temperature = 5000, Saturation = 0.7f },
    };

    private float hour = 12;

    public override void OnUpdate(float deltaTime)
    {
        hour = (hour + deltaTime * 0.1f) % 24;
        var night = (1 + MathF.Cos(hour / 24 * MathF.Tau)) / 2;
        Graphics.Apply(GraphicsProfile.Lerp(Day, Night, night));
    }
}
```

`Graphics.Apply(profile, seconds)` replaces the profile before it.
`Renderer.Change(profile, seconds)` adds to it instead, as the blocks do. A
change that interrupts another goes on from where that one was.

| Part | Settings |
| --- | --- |
| `Sky` | `Top`, `Horizon`, `Ground`, `SunSize` in degrees, `SunBrightness` |
| `Ambient` | `Sky`, `Ground`, `Strength` |
| `Fog` | `Color`, `Density` (0.008 is light haze, 0.1 thick), `StartDistance`, `Height`, `HeightFalloff`, `MaxOpacity`, `SunGlow` |
| `Exposure` | `Compensation` in stops, `Automatic`, `Darkest`, `Brightest`, `SpeedToDark`, `SpeedToBright` |
| `Color` | `Temperature`, `Tint`, `Saturation`, `Contrast`, `Highlights`, `Midtones`, `Shadows` |
| `Bloom` | `Intensity` |
| `Lens` | `Vignette`, `Grain`, `ColorFringe` |
| `Focus` | `Distance`, `FStop` |
| `Motion` | `Blur` |

The sky and the sun's disk are only what one sees. To change the light that
falls on things, change the scene's lights as well.

## A look for a place

A volume gives one place its own look. Put this on a part that fills the cave;
the part can be invisible and a trigger.

```csharp
using SagaEngine.Scripting;

public sealed class Cave : SagaBehavior
{
    private static readonly GraphicsProfile Look = new()
    {
        Fog = { Color = new Color(0.02f, 0.03f, 0.05f), Density = 0.06f, StartDistance = 0 },
        Exposure = { Darkest = 1 },
    };

    public override void OnStart() => Graphics.AddVolume(Self, Look, blendDistance: 5, priority: 1);
}
```

It counts while the camera is inside the object's collider, its trigger or,
with neither, its box, and starts to show `blendDistance` meters outside. Where
volumes overlap, the higher `priority` lies over the lower one. A volume sleeps
while its object is switched off and goes when the object does.

`AddVolume` returns the volume's number, for `Graphics.RemoveVolume(volume)`
and `Renderer.SetVolumeWeight(volume, 0.5f)`.

The order is always the same: the scene, the profile, the volumes, and the
focus last. What the player's quality switches off is not drawn.

## Focus

`Graphics.FocusOn(enemy, fStop: 1.8f, seconds: 0.5f)` keeps an object sharp
while it or the camera moves. Focusing on something else pulls the focus over,
as in a film, and everything is sharp again when the object is gone.

## Surfaces

Objects that share a material look the same. These calls change one object and
leave the others alone; from C# they take any object:

```csharp
using SagaEngine.Scripting;

public sealed class Crystal : SagaBehavior
{
    public override void OnStart() => Graphics.SetSurface(Self, metallic: 0, roughness: 0.1f);

    public override void OnTouch(GameObject other)
    {
        Graphics.SetEmission(Self, Color.Red, 4, seconds: 0.3f);
        Graphics.SetClearCoat(other, 1);
    }

    public override void OnTouchEnd(GameObject other)
    {
        Graphics.ClearEmission(Self, seconds: 1);
        Graphics.ClearSurface(other);
    }
}
```

`metallic` is 0 for stone, wood and plastic and 1 for bare metal. `roughness`
goes from 0, a mirror, to 1, chalk. Leave one out to keep it. The color itself
is `Self.Color`.

Emission shows on the object and glows, but lights nothing around it outside a
place with [indirect light](#reflections-and-indirect-light). Put a lamp there as
well when it should. Parts attached to an object keep their own
surface, so change each one that should.

## Lamp shadows

`Graphics.SetShadows(lamp, true)` lets a point or spot light cast shadows, also
in a scene whose sun casts none. They cost time, and a point light needs six
times as much as a spot light, so give them to the few lamps that matter. How
many cast at once follows the player's quality; the nearest to the camera go
first:

| Quality | Spot lights | or point lights |
| --- | --- | --- |
| Low | 0 | 0 |
| Medium | 12 | 2 |
| High | 24 | 4 |
| Ultra | 36 | 6 |

## Reflections and indirect light

Without more, shiny things reflect only the sky, and the sky lights the shade
everywhere, also in a closed room. Put a big invisible box around a room, such as
a trigger, and give it a light of its own:

```csharp
using SagaEngine.Scripting;

public sealed class ThroneRoom : SagaBehavior
{
    public override void OnStart()
    {
        Graphics.AddReflections(Self);
        Graphics.AddIndirectLight(Self, blendDistance: 2);
    }
}
```

- **Reflections** show the room in metal, glass and polished floors. The box
  should follow the walls, since the picture is fitted to it.
- **Indirect light** is light that bounces: a red carpet tints the wall beside
  it, glowing things light what is around them, and it gets dark where no light
  comes in. Give a closed room a lamp or a window.

Both follow the light by themselves, such as a day that turns to night or a lamp
that goes out, about once a second. Call `Graphics.RefreshLight()` after things
moved, such as a door that opened, and not on every frame.
`Renderer.SetLightRefresh(5)` does it every five seconds.

Good to know:

- One place of each kind counts at a time: the smallest the camera is in, or else
  the last one. In another place the sky's light is used.
- Things that move are left out: what has a body that falls or is pushed, what
  sets off triggers, and what they carry.
- The box runs along the world's axes, also when its object is turned.
- Low quality has neither.

## Particles

A `ParticleEmitter` says what the particles are like. `Graphics.Emit` lets them
come out of an object until you stop it, and `Graphics.Burst` throws out a number
of them at once:

```csharp
using SagaEngine.Scripting;

public sealed class Torch : SagaBehavior
{
    private static readonly ParticleEmitter Fire = new()
    {
        Rate = 60, Lifetime = 0.8f, Speed = 1.5f, Spread = 12,
        Size = 0.3f, EndSize = 0.05f,
        Color = Color.Orange, EndColor = Color.Red with { A = 0 },
        Brightness = 3, Additive = true,
    };

    private static readonly ParticleEmitter Sparks = new()
    {
        Lifetime = 1, Speed = 5, Spread = 180, Size = 0.04f, Color = Color.Yellow,
        Brightness = 6, Additive = true, Acceleration = new Vector3(0, -9.8f, 0),
    };

    private int fire;

    public override void OnStart() => fire = Graphics.Emit(Self, Fire);

    public override void OnTouch(GameObject other)
    {
        Graphics.StopEmitting(fire);
        Graphics.Burst(Self, Sparks, 80);
    }
}
```

| Setting | What it does |
| --- | --- |
| `Rate`, `Lifetime`, `Duration`, `MaxParticles` | Born a second, seconds each lives, seconds new ones are born for (0 is until stopped) and the most at once. |
| `Direction`, `Spread`, `Speed`, `Offset` | Where they fly, degrees they stray from it (180 is all around), how fast, and where they start. Direction and offset turn with the object. |
| `Acceleration`, `Drag` | What pulls on them in the world, and the share of their speed the air takes each second. |
| `Size`, `EndSize`, `Color`, `EndColor` | At birth and at the end. Without an end color they fade out. |
| `Variance` | How much they differ from each other, 0 to 1. |
| `Brightness`, `Additive`, `Lit` | Above 1 they glow. Additive ones add their light, as fire does. The scene's light falls on the others. |
| `Picture` | An object whose picture gives them their shape where it is see-through. It may be invisible. |

Both also take a place in the world instead of an object. Particles wait and slow
down with the game's clock. They fly through walls.

## Decals

A `Decal` is laid over what is already there, such as a bullet hole, a stain or a
sign. Give it to `Graphics.PlaceDecal` with what a ray hit:

```csharp
using SagaEngine.Scripting;

public sealed class Gun : SagaBehavior
{
    public override void OnClick()
    {
        if (!Self.Raycast(Self.Forward, 50, out var hit)) return;
        Graphics.PlaceDecal(hit, new Decal
        {
            Color = Color.Black, Width = 0.15f, Height = 0.15f, Depth = 0.1f,
            Seconds = 20, FadeSeconds = 2,
        });
    }
}
```

It moves with the object that was hit and goes with it. Without a hit, give a
place and the direction away from the surface:
`Graphics.PlaceDecal(new Vector3(0, 0, 0), Vector3.Up, new Decal { Roughness = 0.05f });`

- `Picture` is an object whose picture it shows; the object may be invisible.
  Without one the decal is a round spot in its `Color`.
- `Depth` is how far it reaches through the surface. Everything solid in there is
  covered, also someone who walks by, so keep it small.
- `Turn` turns it on the surface, and `Roughness` and `Metallic` change the
  surface below it: a low roughness looks wet.
- `Seconds` is how long it stays; 0 is until `Graphics.RemoveDecal(number, 1)`,
  `Graphics.ClearDecals(1)` or the end of the scene.

The player's quality sets how many show at once; the nearest to the camera go
first. A scene keeps up to 256 emitters and 1024 decals, and a new one takes the
place of the oldest.

| Quality | Particles | Decals |
| --- | --- | --- |
| Low | 16384 | 32 |
| Medium | 32768 | 64 |
| High | 65536 | 128 |
| Ultra | 131072 | 128 |

## A settings menu

```csharp
Graphics.Quality = GraphicsQuality.High;
Graphics.RenderScale = 0.85f;
Graphics.VSync = true;
Graphics.Fullscreen = true;
```

Each can be read as well. They change at once and are
[saved on the player's computer](../make/graphics.md#settings-for-players), so
change them only when the player asks. `Renderer.RecommendedQuality` is what
fits their graphics card.

## More control

| C# | What it does |
| --- | --- |
| `Renderer.Change(profile, 1);` | Changes only what the profile sets. |
| `Renderer.SetFog(0.02f, 10, 0.1f, 1);` | Density, clear meters around the camera, and how fast it thins out with height. |
| `Renderer.SetSunDisk(5, 20, 1);` | Degrees wide and how bright, in the sky only. |
| `Renderer.SetExposureRange(0, 12, 1);` | The darkest and brightest place the picture gets used to, in EV. |
| `Renderer.FocusAt(5, 2, 0.5f);` | A distance in place of an object. |
| `Renderer.SetFilm(0.2f, 0.1f, 1);` | Film grain and colored edges. |
| `Renderer.SetLightRefresh(5);` | Seconds between drawings of reflections and indirect light; 0 is only when the light changes. |
| `Renderer.SetVolumeWeight(volume, 0.5f);` | How much of a volume shows. |

## With several players

Each player has their own screen, so a call counts only on the machine that
runs the behavior. Mark a behavior [`[Client]`](../multiplayer/multiplayer.md)
when every player should see it, such as the day and night above. A new scene
starts from its own look; the player's settings stay.
