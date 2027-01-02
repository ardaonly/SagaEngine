// SPDX-License-Identifier: MPL-2.0
namespace SagaEngine.Scripting;

/// <summary>What a sound call does; matches the native ScriptSoundOperation.</summary>
internal enum SoundOperation
{
    Play = 0,
    PlayAt = 1,
    Stop = 2,
    IsPlaying = 3,
}

/// <summary>What a script asks of an object's animation; matches ScriptAnimationOperation.</summary>
internal enum AnimationOperation
{
    Play = 0,
    Stop = 1,
    IsPlaying = 2,
    Frame = 3,
    TakeEvent = 4,
    Keep = 5,
    Once = 6,
    Pause = 7,
    Resume = 8,
    Pace = 9,
    NextChange = 10,
    Ended = 11,
    Progress = 12,
}

/// <summary>
/// Sounds from the project's sound banks, named by their events, such as
/// "door.open". A bank is a .bank.json file listed under audioBanks in the
/// project; an event picks one of its clips and says how loud it is, whether
/// it loops and whether it comes from a place. Use
/// <see cref="GameObject.PlaySound"/> for a sound that comes from an object.
/// </summary>
public sealed class ScriptSound
{
    internal ScriptSound(NativeScriptHost? host) { Host = host; }

    private NativeScriptHost? Host { get; }

    /// <summary>
    /// Plays <paramref name="soundEvent"/> for the player as it is, from no
    /// place, such as music or a menu click. Returns the playing sound, or 0
    /// when there is no such event or the game has no sound.
    /// </summary>
    public int Play(string soundEvent) =>
        Host is not null && Host.Sound(SoundOperation.Play, soundEvent, 0, 0, out var play) ? play : 0;

    /// <summary>Stops a playing sound; false when it had already ended.</summary>
    public bool Stop(int sound) =>
        sound != 0 && Host is not null && Host.Sound(SoundOperation.Stop, "", 0, sound, out var stopped) &&
        stopped != 0;

    /// <summary>Whether <paramref name="sound"/> is still playing.</summary>
    public bool IsPlaying(int sound) =>
        sound != 0 && Host is not null && Host.Sound(SoundOperation.IsPlaying, "", 0, sound, out var playing) &&
        playing != 0;
}
