# Audio

Game Basics plays a sound: `PlaySound("saga.coin");`. The Audio package looks
after how the whole game sounds: its music, its volumes and how far away a
sound is heard. Add **Audio** from the Packages panel, then use its blocks or
its C#. Both play the same [sounds](game-logic.md#sounds), and a project can
use both.

```csharp
using SagaEngine.Scripting;

public sealed class BossRoom : SagaBehavior
{
    public override void OnTouch(GameObject other)
    {
        Audio.PlayMusic("boss-theme", 2);
        Audio.PlaySpeech("boss-hello");
    }
}
```

## Blocks

| Block | C# | What it does |
| --- | --- | --- |
| play the music "saga.music" and fade over 1 seconds | `Audio.PlayMusic("saga.music", 1);` | Plays round and round and fades over from the music before it. |
| stop the music over 1 seconds | `Audio.StopMusic(1);` | Fades it out; 0 stops it at once. |
| pause the music, go on with the music | `Audio.PauseMusic();` `Audio.ResumeMusic();` | Goes on from where it paused. |
| if the music "saga.music" is playing | `Audio.IsMusicPlaying("saga.music")` | `""` asks about any music. |
| play the sound "saga.coin" here, heard up to 20 meters away | `Audio.PlayHere("saga.coin", 20);` | Loud next to this object and silent that far away. It follows the object. |
| play the sound "saga.step" up to 10 percent different each time | `Audio.PlayVaried("saga.step", 10);` | A little higher or lower every time, for steps, hits and coins. |
| play the speech "hello" over quieter music | `Audio.PlaySpeech("hello");` | The music comes back when the speech ends. |
| set the music volume to 50 percent | `Audio.SetMusicVolume(50);` | Also for the game, the sound effects and speech. |
| pause every sound, go on with every sound | `Audio.PauseAll();` `Audio.ResumeAll();` | For a pause menu. Sounds that start later still play. |

## Music

Music plays on when the scene changes, and asking for the music that already
plays changes nothing. So every scene can ask for its own in "When the game
starts". A misspelled name leaves the old music on.

Use this in place of the Kit's Background Music, not together with it: that
part plays its tune through Game Basics, and both would be heard.

## A settings menu

`Audio.Volume`, `MusicVolume`, `EffectsVolume` and `SpeechVolume` read the
volumes, from 0 to 100. The game's own volume counts on top of the others.
They stay from scene to scene and start at 100 when the game starts; keep them
with [Save & Load](saving-progress.md) to have them the next time.

A sound belongs to the sound effects unless its bank says otherwise with
`"bus": "music"`, `"voice"` (speech) or `"ui"` (menu sounds, which go on while
the others are paused). `PlayMusic` and `PlaySpeech` choose it themselves.

## With several players

Each player hears their own game. A call counts only on the machine that runs
the object, and volumes are never shared.

## More control

Every play gives a number for that sound, or 0 when nothing plays. The low
level, `Mixer`, changes it while it plays. Here volume and pitch are 1 for as
made.

```csharp
private int engine;

public override void OnStart() =>
    engine = Mixer.Play("engine", new SoundOptions { Loop = true, From = Self, Range = 40 });

public override void OnUpdate(float deltaTime) =>
    Mixer.SetPitch(engine, 1 + Self.Velocity.Length / 20);
```

| C# | What it does |
| --- | --- |
| `Mixer.Play("rain", new SoundOptions { Volume = 0.5f, FadeIn = 3 });` | Plays with a volume, pitch, fade-in, loop, group, object and range of your own. |
| `Mixer.SetVolume(sound, 0.2f, 1);` | Gets there in 1 second. |
| `Mixer.SetPitch(sound, 1.5f);` | Higher and faster. |
| `Mixer.FadeOut(sound, 2);` | Fades out and ends. |
| `Mixer.Pause(sound);` `Mixer.Resume(sound);` | One sound alone. |
| `Mixer.SetGroupVolume(AudioGroup.Menu, 0.5f, 1);` | One group: `Effects`, `Music`, `Speech`, `Menu` or `All`. |
| `Mixer.SetMusicUnderSpeech(0.35f, 0.3f);` | How loud music is under speech, and how long it takes to get there. |

The calls return false when that sound has ended.
