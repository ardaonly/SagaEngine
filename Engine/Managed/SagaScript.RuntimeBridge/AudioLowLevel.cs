// SPDX-License-Identifier: MPL-2.0
/// @file AudioLowLevel.cs
/// @brief com.saga.audio low level: live changes to one sound and to each group.

namespace SagaEngine.Scripting;

/// <summary>A part of the mix with a volume of its own.</summary>
public enum AudioGroup
{
    /// <summary>Everything that no other group has, such as coins and steps.</summary>
    Effects = 0,
    Music = 1,
    /// <summary>Speech; the music gets quieter while it plays.</summary>
    Speech = 2,
    /// <summary>Menu sounds, which go on while the others are paused.</summary>
    Menu = 3,
    /// <summary>The whole game, on top of each group's own volume.</summary>
    All = 4,
}

/// <summary>How one sound plays. What is not set stays as its sound bank says.</summary>
public readonly record struct SoundOptions()
{
    /// <summary>1 is as loud as made, 2 twice as much.</summary>
    public float Volume { get; init; } = 1f;

    /// <summary>1 is as made; 2 is twice as fast and an octave higher.</summary>
    public float Pitch { get; init; } = 1f;

    /// <summary>Seconds it takes to get loud.</summary>
    public float FadeIn { get; init; }

    /// <summary>Whether it plays round and round; null leaves it to the bank.</summary>
    public bool? Loop { get; init; }

    /// <summary>The group it belongs to; null leaves it to the bank.</summary>
    public AudioGroup? Group { get; init; }

    /// <summary>The object it comes from; null plays it from no place.</summary>
    public GameObject? From { get; init; }

    /// <summary>With <see cref="From"/>, how many meters away it falls silent; 0 leaves it to the bank.</summary>
    public float Range { get; init; }
}

/// <summary>
/// Exact control of sounds, reached from a behavior as <c>Mixer</c>. Part of
/// the com.saga.audio package. A sound is the number that Play gave; a call
/// returns false when that sound has ended. Volumes are 1 for as made.
/// </summary>
public sealed class ScriptMixer
{
    private readonly SagaScript script;

    internal ScriptMixer(SagaScript script)
    {
        this.script = script;
    }

    private bool Ask(MixOperation operation, int sound, params ReadOnlySpan<float> numbers) =>
        ScriptAudio.Ask(script, operation, 0, Math.Max(sound, 0), "", numbers) != 0;

    /// <summary>Plays a sound with <paramref name="options"/>; returns the playing sound, or 0.</summary>
    public int Play(string sound, SoundOptions options)
    {
        if (options.Group == AudioGroup.All) options = options with { Group = null };
        if (options.From is { IsValid: false }) return 0;
        return (int)ScriptAudio.Ask(script, MixOperation.Play, options.From?.EntityHandle ?? 0, 0, sound,
            options.Volume, options.Pitch, options.FadeIn, options.Loop is { } loop ? (loop ? 1 : 0) : -1,
            options.Group is { } group ? (float)group : -1, options.From is null ? 0 : options.Range);
    }

    /// <summary>Changes how loud a playing sound is.</summary>
    [SagaBlock("sound {sound}: volume {volume} over {seconds} seconds", Category = "Looks", Level = BlockLevel.Low,
        Code = "Mixer.SetVolume({sound}, {volume}, {seconds});", Description = "1 is as loud as made and 0 is silent.")]
    public bool SetVolume(int sound, float volume, float seconds = 0f) =>
        Ask(MixOperation.SetVolume, sound, volume, seconds);

    /// <summary>Changes how high and fast a playing sound is, such as an engine that revs up.</summary>
    [SagaBlock("sound {sound}: pitch {pitch}", Category = "Looks", Level = BlockLevel.Low,
        Code = "Mixer.SetPitch({sound}, {pitch});", Description = "1 is as made; 2 is twice as fast and higher.")]
    public bool SetPitch(int sound, float pitch) => Ask(MixOperation.SetPitch, sound, pitch);

    /// <summary>Fades a playing sound out and ends it.</summary>
    [SagaBlock("sound {sound}: fade out over {seconds} seconds", Category = "Looks", Level = BlockLevel.Low,
        Code = "Mixer.FadeOut({sound}, {seconds});", Description = "The sound ends when it is silent.")]
    public bool FadeOut(int sound, float seconds = 1f) => Ask(MixOperation.FadeOut, sound, seconds);

    /// <summary>Pauses one sound where it is.</summary>
    [SagaBlock("sound {sound}: {~}", Category = "Looks", Level = BlockLevel.Low, Family = "pause sound",
        Choice = "pause", Code = "Mixer.Pause({sound});", Description = "Going on starts from where it paused.")]
    public bool Pause(int sound) => Ask(MixOperation.Pause, sound);

    /// <summary>Goes on with a paused sound.</summary>
    [SagaBlock("sound {sound}: {~}", Category = "Looks", Level = BlockLevel.Low, Family = "pause sound",
        Choice = "go on", Code = "Mixer.Resume({sound});", Description = "Going on starts from where it paused.")]
    public bool Resume(int sound) => Ask(MixOperation.Resume, sound);

    /// <summary>Changes how loud a group is, 0 to 4.</summary>
    public bool SetGroupVolume(AudioGroup group, float volume, float seconds = 0f) =>
        Ask(MixOperation.SetGroup, 0, (float)group, volume, seconds);

    /// <summary>How loud a group is; 1 is as made.</summary>
    public float GetGroupVolume(AudioGroup group) =>
        (float)ScriptAudio.Ask(script, MixOperation.GetGroup, 0, 0, "", (float)group);

    /// <summary>How loud the music is under speech, 0 to 1, and how long it takes to get there.</summary>
    [SagaBlock("music under speech: volume {volume}, reached in {seconds} seconds", Category = "Looks",
        Level = BlockLevel.Low, Code = "Mixer.SetMusicUnderSpeech({volume}, {seconds});",
        Description = "0.35 at first. 1 leaves the music as it is.")]
    public bool SetMusicUnderSpeech(float volume, float seconds = 0.3f) => Ask(MixOperation.Duck, 0, volume, seconds);
}
