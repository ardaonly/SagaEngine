# Audio banks

Run `SagaSandbox.exe audio_test` and open **Audio Emitters → Variations**.
Use **Play step** to audition surface pools and **Start turbine** to hear a continuous
parameter change. The scene creates its own demo sounds. **Playback** accepts a
custom bank and event name and can render an isolated event to a new WAV file.

## Version 2

Paths are relative to the bank directory. Event names must be unique across
loaded banks. Version 1 retains its original cycling fallback and scalar choices.

```json
{
  "version": 2,
  "events": {
    "Play_Footstep": {
      "clips": ["stone-a.wav", "stone-b.wav", "stone-c.wav", "wood.wav", "soft.wav"],
      "spatial": true,
      "selector": "SurfaceType",
      "choices": { "Stone": [0, 1, 2], "Wood": 3, "Default": 4 },
      "selection": "random",
      "weights": [3, 2, 1, 1, 1],
      "noRepeat": 1,
      "gainDbRange": [-2, 0],
      "pitchSemitones": [-0.5, 0.5],
      "parameters": {
        "Intensity": { "default": 0.5, "points": [[0, -12, -2], [0.5, -4, 0], [1, 0, 2]] }
      }
    }
  }
}
```

- An object switch overrides global state. A missing or unmatched selection uses
  the explicit `Default` pool. Without it playback returns an invalid ID and
  records a diagnostic. Omitting the selector uses all clips.
- The default selection mode is `sequence`. In `random` mode specify one positive
  weight per clip or omit weights for uniform selection. `noRepeat` accepts 0–16
  and excludes at most the pool size minus one. Histories are scoped to event,
  object and pool, bounded to 4096 entries per event, and reset on unregister
  or bank replacement. Failed admissions leave the sequence intact.
- Set `PlaybackConfig::variationSeed` for reproducible draws. Gain and pitch
  offsets are sampled once per voice. Each curve point contains input, gain
  offset in dB and pitch offset in semitones. Use 2–64 strictly increasing
  inputs and up to eight parameters. Values interpolate linearly and clamp at
  the endpoints. Combined offsets clamp to -96…24 dB and -24…24 semitones.
  Pitch changes playback speed and duration.
- Set a global parameter with `SetGlobalRTPC`, override it with `SetObjectRTPC`
  and restore inheritance with `ClearObjectRTPC`. The named mixer controls
  MasterVolume, EffectsVolume, MusicVolume, UIVolume and VoiceVolume use linear
  gain. Use separate names for curves. `GetVoiceInfo` reports the zero-based
  clip index and current source gain and rate, before spatialization and buses.
- `LoadBankAsync` prepares one candidate at a time. Poll or dispatch to publish.
  Resident clips share decoded samples within one bank generation. `stream`
  opens a decoder per voice. `prime` prepares the first instance at load time.
  Only looping resident effects are eligible for virtualization.

## Spatial emitters

In Audio Lab open **Audio Emitters → Geometry** and select **Play water**.
Drag the amber listener around the map. The green dot is the effective emitting
point. **Point A/B** switches to a point source at the origin without restarting
the loop. **Orbit** restores automatic listener movement.

Use a spatial event, a distinct nonzero object ID and one shape per owner.
The shape is local to the pose passed to `SetEmitterShape` (world space by
default). Move or rotate it with `SetObjectTransform`. Sphere, capsule, AABB,
oriented box and spline tube queries use Runtime Math. Bindings also supply
the current `Distance` parameter and the location used for intent filtering.
`ClearEmitterShape` restores point playback at the current pose and releases
the native Distance override. Unregistering the owner releases the shape.

```cpp
using namespace SagaEngine;
const std::array<Math::Vec3, 3> knots{{{-20,0,0}, {0,0,5}, {20,0,0}}};
if (auto path = Math::Spline3::FromCatmullRom(knots))
{
    Audio::AudioSpline river{std::make_shared<const Math::Spline3>(std::move(*path)), 1.5f};
    audio.RegisterObject(owner);
    if (audio.SetEmitterShape(owner, river))
        (void)audio.Play("River", owner);
}
```

The tube radius uses world units. Inside a solid, the effective position is
the listener. For splines, `GetEmitterSample` reports the listener gap and
the separate arc length along the path. Near a hairpin, the previous station
may be held within `branchTolerance` (default 0.15). Use zero for exact nearest
point selection. Projection runs when the listener or owner moves. Cost scales
with the number of bound emitters and curve segments. Each playing event uses
one voice regardless of path complexity.

## Crowd playback and spatial LOD

Open **Audio Emitters > Crowd** in `SagaSandbox.exe audio_test`. Start the plaza,
drag the listener or let it orbit, and change the population. The rings show
the distance thresholds. Hover a voice marker to inspect its contribution.
The generated clips are footsteps, overlapping footsteps with murmurs, and
a diffuse background. Each is a resident mono spatial effects loop.

```cpp
#include <SagaEngine/Audio/AudioCrowd.h>

// Keep the crowd alive across frames and destroy it before the engine.
Audio::AudioCrowd plaza(audio, {"Lab_Walker", "Lab_Gathering", "Lab_Plaza"});
// On each control tick after SetListenerContext, pass a complete snapshot.
const std::array<Audio::CrowdSource, 2> people{{{1, {4,0,0}}, {2, {14,0,3}, 0.6f}}};
if (plaza.Update(people, dt))
{
    const auto counts = plaza.Stats();
    // Inspect counts.represented, counts.outside, counts.omitted and counts.inactive.
}
```

Use one crowd per sound family and stable unique source IDs. A crowd uses
native playback and keeps its own placements separate from game objects.
Invalid positions and activity outside (0, 1] are inactive. A duplicate
active ID rejects the snapshot and leaves the previous mix intact.

The defaults select up to six individuals within 8 world units, four groups
within 30, and two ambience loops within 85. The radii have a one-unit
hysteresis margin. The strongest cells retain their positions while unselected
cells feed the nearest ambience loop by attenuated power. This approximates
direction at distance. Groups smooth position and gain, and each loop has a
stable starting offset. The three quotas together must fit within 64 slots.
Releasing voices occupy slots for up to 12 ms. A replacement may wait until
the next update, which is reflected in the omitted count. Represented sources
include virtual voices. The engine still enforces its global voice limits.

Geometry projection now lives in Math. The existing Audio shape names and
`ProjectEmitter` entry point remain available. Other modules can use
`Math::ProjectToShape`, `Math::CellAt` and `Math::WeightedCentroid3` directly.
