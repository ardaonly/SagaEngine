# Microphone

Choose **Packages → Microphone → Add to project**. The module
`microphone.highlevel` adds blocks to **Detect** and **Looks**. It works
without an [Audio](audio.md) package or any sound files.

## Make a monster repeat the player's last words

Put these blocks on the monster.

1. Under **When the game starts**, add **ask to use the microphone**.
2. Under **Forever**, add **when E is pressed** and put the next three blocks inside it.
3. **Keep the last 5 seconds from the microphone**.
4. **Set recording pitch to 0.75 times normal**.
5. **Play the recording here within 20 meters**.

Choose Play, allow access, say something and press E. Walk away from the
monster to hear its voice fade. Wear headphones so the microphone doesn't
pick up the reply. In C# the monster can check that it heard something
before playing the recording.

```csharp
using SagaEngine.Scripting;

public sealed class Mimic : SagaBehavior
{
    public override void OnStart()
    {
        Microphone.Enable();
        Microphone.SetPitch(0.75f);
    }

    public override void OnUpdate(float dt)
    {
        if (Input.IsPressed("E") && Microphone.KeepLast(5))
            Microphone.PlayHere(20);
    }
}
```

## React to a clap

Watch **microphone level in percent** (`Microphone.Level`) in a quiet room
and then clap. Pick a threshold between those two readings. Under **Forever**,
use **if microphone level just rose above 70 percent** to trigger a door once.
In C# check `Microphone.WentAbove(70)` each frame. It triggers again after the
level drops to 70 or below. Use `Microphone.Above(70)` for a light that stays
on while the sound is loud. The level measures recent peaks from 0 to 100.
Any loud sound can trigger it.

## Permission and recording

The game asks once per session. The player can decline or press **F8** to
revoke access, stop playback and clear the recording for the rest of the
session. The window title shows when the microphone is on. Losing focus stops
capture and discards the recent sound. Returning starts a fresh interval.

Check `Microphone.IsListening()` on a later frame. Offer a key or a button
when `Microphone.IsUnavailable()` is true, including after a refusal, device
failure or in a headless game.

The package keeps up to ten seconds of recent audio in memory and one saved
clip shared by the scene. It never writes audio to disk or sends it over the
network. Leaving the scene clears both and stops listening.

| C# | What happens |
| --- | --- |
| `Microphone.KeepLast(5)` | Copies up to five seconds, replacing the clip. Ask for more than zero and at most ten seconds. Returns false if the duration is invalid or no samples are available. |
| `Microphone.HasRecording()` | Checks whether a clip is ready. |
| `Microphone.SetPitch(0.75f)` | Sets this behavior's next playbacks. 0.5 is low and slow, 1 is normal and 2 is high and fast. |
| `Microphone.Play()` | Plays the clip everywhere, replacing any previous playback. |
| `Microphone.PlayHere(20)` | Plays from this object. The sound follows it and fades to silence at 20 meters. |
| `Microphone.PlayFrom("monster", 20)` | Plays from the object with the given scene ID. Write the ID in quotes. |
| `Microphone.Stop()` | Stops playback and keeps the clip. |
| `Microphone.Clear()` | Stops playback and forgets the clip and recent sound. Listening continues. |
| `Microphone.Disable()` | Clears the sound and stops listening. The game can ask to listen again with `Enable()` if the player still allows it. |
