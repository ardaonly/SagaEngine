// SPDX-License-Identifier: MPL-2.0
namespace SagaEngine.Scripting;

public abstract partial class SagaScript
{
    private ScriptMicrophone? microphone;

    /// <summary>Local voice input and playback (com.saga.microphone).</summary>
    protected ScriptMicrophone Microphone => microphone ??= new ScriptMicrophone(this);
}

/// <summary>
/// One local microphone and one in-memory clip shared by the scene.
/// Each behavior chooses its own playback pitch and watches its own thresholds.
/// </summary>
public sealed class ScriptMicrophone
{
    private readonly SagaScript script;
    private readonly bool[] above = new bool[101];
    private float pitch = 1;

    internal ScriptMicrophone(SagaScript script) => this.script = script;

    private double Ask(MixOperation op, long entity = 0, float a = 0, float b = 0) =>
        ScriptAudio.Ask(script, op, entity, 0, "", a, b);

    /// <summary>Ask the player once for this session. Check IsListening on a later frame.</summary>
    [SagaBlock("ask to use the microphone", Category = "Detect",
        Description = "Asks the player before listening. F8 stops listening and clears the clip for this session.")]
    public void Enable() => Ask(MixOperation.MicEnable);

    /// <summary>Stop listening and playing, and forget the clip and recent sound.</summary>
    [SagaBlock("turn off the microphone and forget the recording", Category = "Detect")]
    public void Disable()
    {
        Ask(MixOperation.MicDisable);
        Array.Clear(above);
    }

    [SagaBlock("if the microphone is listening", Category = "Detect")]
    public bool IsListening() => Ask(MixOperation.MicListening) != 0;

    [SagaBlock("if the microphone is unavailable", Category = "Detect",
        Description = "True after refusal, F8, a device failure or when running without a window.")]
    public bool IsUnavailable() => Ask(MixOperation.MicUnavailable) != 0;

    /// <summary>Recent peak from 0 (silence) to 100 (full scale). Zero while off.</summary>
    public float Level => (float)Ask(MixOperation.MicLevel);

    [SagaBlock("if microphone level is above {percent} percent", Category = "Detect")]
    public bool Above(float percent = 70) => percent >= 0 && Level > percent;

    /// <summary>Check each frame. Fires once until the level drops back to the threshold.</summary>
    [SagaBlock("if microphone level just rose above {percent} percent", Category = "Detect",
        Description = "Use every frame. Each whole percentage has its own trigger in this behavior.")]
    public bool WentAbove(int percent = 70)
    {
        if (percent is < 0 or > 100) return false;
        bool wasAbove = above[percent];
        above[percent] = Above(percent);
        return above[percent] && !wasAbove;
    }

    /// <summary>Keep up to the last ten seconds. An invalid duration leaves the old clip alone.</summary>
    [SagaBlock("keep the last {seconds} seconds from the microphone", Category = "Looks",
        Description = "Keep what has been heard so far, up to 10 seconds. Replaces the scene's previous clip.")]
    public bool KeepLast(float seconds = 5) => Ask(MixOperation.MicKeep, a: seconds) != 0;

    [SagaBlock("if I have a microphone recording", Category = "Detect")]
    public bool HasRecording() => Ask(MixOperation.MicHasClip) != 0;

    [SagaBlock("set recording pitch to {speed} times normal", Category = "Looks",
        Description = "For the next playback. 0.5 is lower and slower, 2 is higher and faster.")]
    public void SetPitch(float speed = 1)
    {
        if (float.IsFinite(speed)) pitch = Math.Clamp(speed, 0.5f, 2f);
    }

    [SagaBlock("play the microphone recording", Category = "Looks")]
    public bool Play() => Ask(MixOperation.MicPlay, a: pitch) != 0;

    [SagaBlock("play the recording here within {meters} meters", Category = "Looks")]
    public bool PlayHere(float meters = 20) => PlayAt(script.Context.Self, meters);

    [SagaBlock("play the recording from {target} within {meters} meters", Category = "Looks")]
    public bool PlayFrom(string target = "monster", float meters = 20) =>
        PlayAt(script.Context.World.Find(target), meters);

    private bool PlayAt(GameObject source, float meters) =>
        source.IsValid && meters > 0 && Ask(MixOperation.MicPlay, source.EntityHandle, pitch, meters) != 0;

    [SagaBlock("stop playing the recording", Category = "Looks")]
    public void Stop() => Ask(MixOperation.MicStop);

    [SagaBlock("forget the recording and recent sound", Category = "Looks")]
    public void Clear()
    {
        Ask(MixOperation.MicClear);
        Array.Clear(above);
    }
}
