// SPDX-License-Identifier: MPL-2.0
/// @file AudioHighLevel.cs
/// @brief com.saga.audio high level: music, volumes, nearby sounds and speech.
///
/// Game Basics plays a sound; this package decides how the game sounds as a
/// whole. Sounds are the same events from the project's sound banks.

namespace SagaEngine.Scripting;

/// <summary>What a script asks of the mix; matches the native ScriptMixOperation.</summary>
internal enum MixOperation
{
    PlayMusic = 0,
    StopMusic = 1,
    PauseMusic = 2,
    MusicPlaying = 3,
    Play = 4,
    SetVolume = 5,
    SetPitch = 6,
    FadeOut = 7,
    Pause = 8,
    Resume = 9,
    SetGroup = 10,
    GetGroup = 11,
    Duck = 12,
    PauseAll = 13,
    MicEnable = 14,
    MicDisable = 15,
    MicListening = 16,
    MicUnavailable = 17,
    MicLevel = 18,
    MicKeep = 19,
    MicHasClip = 20,
    MicPlay = 21,
    MicStop = 22,
    MicClear = 23,
}

/// <summary>
/// Music, volumes and how sounds are heard, reached from a behavior as
/// <c>Audio</c>. Part of the com.saga.audio package. Each player hears their
/// own game; music and volumes stay when the scene changes.
/// </summary>
public sealed class ScriptAudio
{
    private readonly SagaScript script;

    internal ScriptAudio(SagaScript script)
    {
        this.script = script;
    }

    internal static double Ask(SagaScript script, MixOperation operation, long entity, int sound, string soundEvent,
        params ReadOnlySpan<float> numbers) =>
        script.Context.Self.Host is { } host &&
        host.Mix(operation, entity, sound, soundEvent, numbers, out var result) ? result : 0;

    private double Ask(MixOperation operation, string soundEvent, params ReadOnlySpan<float> numbers) =>
        Ask(script, operation, 0, 0, soundEvent, numbers);

    private int Play(string sound, long entity, float pitch, float group, float meters) =>
        (int)Ask(script, MixOperation.Play, entity, 0, sound, 1, pitch, 0, -1, group, meters);

    /// <summary>
    /// Plays <paramref name="music"/> round and round and fades over from the
    /// music before it. Music that plays already just goes on, so every scene
    /// can ask for its own. Returns the playing sound, or 0.
    /// </summary>
    [SagaBlock("play the music {music} and fade over {seconds} seconds", Category = "Looks",
        Description = "Plays round and round, also in the next scene. The music before it fades out.")]
    public int PlayMusic(string music = "saga.music", float seconds = 1f) =>
        (int)Ask(MixOperation.PlayMusic, music, seconds);

    /// <summary>Fades the music out.</summary>
    [SagaBlock("stop the music over {seconds} seconds", Category = "Looks",
        Description = "0 stops it at once.")]
    public void StopMusic(float seconds = 1f) => Ask(MixOperation.StopMusic, "", seconds);

    /// <summary>Pauses the music where it is.</summary>
    [SagaBlock("{~} the music", Category = "Looks", Family = "pause music", Choice = "pause",
        Description = "Going on starts from where it paused.")]
    public void PauseMusic() => Ask(MixOperation.PauseMusic, "", 1);

    /// <summary>Goes on with paused music.</summary>
    [SagaBlock("{~} the music", Category = "Looks", Family = "pause music", Choice = "go on with",
        Description = "Going on starts from where it paused.")]
    public void ResumeMusic() => Ask(MixOperation.PauseMusic, "", 0);

    /// <summary>Whether <paramref name="music"/> plays now; "" asks about any music.</summary>
    [SagaBlock("if the music {music} is playing", Category = "Looks",
        Description = "Paused music is not playing.")]
    public bool IsMusicPlaying(string music = "saga.music") => Ask(MixOperation.MusicPlaying, music) != 0;

    /// <summary>
    /// Plays <paramref name="sound"/> from where this object is: loud next to
    /// it and silent <paramref name="meters"/> away. It follows the object.
    /// Any sound works, also one that was not made for it. Returns the
    /// playing sound, or 0.
    /// </summary>
    [SagaBlock("play the sound {sound} here, heard up to {meters} meters away", Category = "Looks",
        Description = "Loud next to this object, quieter further away. It follows the object.")]
    public int PlayHere(string sound = "saga.coin", float meters = 20f) =>
        meters > 0 ? Play(sound, script.Context.Self.EntityHandle, 1, -1, meters) : 0;

    /// <summary>
    /// Plays <paramref name="sound"/> up to <paramref name="percent"/> higher
    /// or lower each time, so steps and shots do not sound like a machine.
    /// </summary>
    [SagaBlock("play the sound {sound} up to {percent} percent different each time", Category = "Looks",
        Description = "A little higher or lower every time. Good for steps, hits and coins.")]
    public int PlayVaried(string sound = "saga.step", float percent = 10f)
    {
        var most = Math.Clamp(float.IsFinite(percent) ? percent : 0, 0, 90) / 100f;
        return Play(sound, 0, 1 + (Random.Shared.NextSingle() * 2 - 1) * most, -1, 0);
    }

    /// <summary>
    /// Plays <paramref name="sound"/> as speech: the music gets quieter until
    /// it ends, and the speech volume sets how loud it is.
    /// </summary>
    [SagaBlock("play the speech {sound} over quieter music", Category = "Looks",
        Description = "The music comes back when the speech ends.")]
    public int PlaySpeech(string sound) => Play(sound, 0, 1, (float)AudioGroup.Speech, 0);

    /// <summary>Pauses every sound that plays now, such as for a pause menu. New sounds still play.</summary>
    [SagaBlock("{~} every sound", Category = "Looks", Family = "pause all", Choice = "pause",
        Description = "For a pause menu. Sounds that start later still play.")]
    public void PauseAll() => Ask(MixOperation.PauseAll, "", 1);

    /// <summary>Goes on with what <see cref="PauseAll"/> paused.</summary>
    [SagaBlock("{~} every sound", Category = "Looks", Family = "pause all", Choice = "go on with",
        Description = "For a pause menu. Sounds that start later still play.")]
    public void ResumeAll() => Ask(MixOperation.PauseAll, "", 0);

    private const string VolumeHint = "0 is silent and 100 is as loud as made. It stays in the next scene.";

    /// <summary>How loud the whole game is, 0 to 100.</summary>
    public float Volume => GetVolume(AudioGroup.All);

    /// <summary>How loud the music is, 0 to 100.</summary>
    public float MusicVolume => GetVolume(AudioGroup.Music);

    /// <summary>How loud the sound effects are, 0 to 100.</summary>
    public float EffectsVolume => GetVolume(AudioGroup.Effects);

    /// <summary>How loud speech is, 0 to 100.</summary>
    public float SpeechVolume => GetVolume(AudioGroup.Speech);

    /// <summary>Sets how loud the whole game is, 0 to 100.</summary>
    [SagaBlock("set the {~} volume to {percent} percent", Category = "Looks", Family = "volume",
        Choice = "game", Description = VolumeHint)]
    public void SetVolume(float percent) => SetVolume(AudioGroup.All, percent);

    /// <summary>Sets how loud the music is, 0 to 100.</summary>
    [SagaBlock("set the {~} volume to {percent} percent", Category = "Looks", Family = "volume",
        Choice = "music", Description = VolumeHint)]
    public void SetMusicVolume(float percent) => SetVolume(AudioGroup.Music, percent);

    /// <summary>Sets how loud the sound effects are, 0 to 100.</summary>
    [SagaBlock("set the {~} volume to {percent} percent", Category = "Looks", Family = "volume",
        Choice = "sound effects", Description = VolumeHint)]
    public void SetEffectsVolume(float percent) => SetVolume(AudioGroup.Effects, percent);

    /// <summary>Sets how loud speech is, 0 to 100.</summary>
    [SagaBlock("set the {~} volume to {percent} percent", Category = "Looks", Family = "volume",
        Choice = "speech", Description = VolumeHint)]
    public void SetSpeechVolume(float percent) => SetVolume(AudioGroup.Speech, percent);

    private float GetVolume(AudioGroup group) =>
        MathF.Round((float)Ask(MixOperation.GetGroup, "", (float)group) * 100f, 2);

    private void SetVolume(AudioGroup group, float percent)
    {
        if (float.IsFinite(percent))
            Ask(MixOperation.SetGroup, "", (float)group, Math.Clamp(percent, 0, 100) / 100f, 0.05f);
    }
}
