// SPDX-License-Identifier: MPL-2.0
namespace SagaEngine.Scripting;

public abstract partial class SagaScript
{
    private ScriptAnimation? animation;

    /// <summary>The animations of this object's character (com.saga.animation).</summary>
    protected ScriptAnimation Animation => animation ??= new ScriptAnimation(this);
}

/// <summary>
/// Brings a character to life: plays the animations its model came with and
/// moves softly from one to the next. It works on the character this behavior
/// is on, or on the nearest one below it, such as the model inside a player.
/// For another object use <see cref="GameObject.PlayAnimation"/>.
/// </summary>
public sealed class ScriptAnimation
{
    private const float MaxSpeed = 10;
    private const float MaxChange = 5;
    private const double ProgressParts = 1_000_000;

    private readonly SagaScript script;
    private readonly HashSet<string> said = new(StringComparer.Ordinal);

    internal ScriptAnimation(SagaScript script) => this.script = script;

    /// <summary>
    /// Plays <paramref name="clip"/> from now on, such as "Run". One that
    /// repeats goes round until another is played; one that does not rests on
    /// its last pose, as in falling down. Asking again for the one that already
    /// plays only changes its speed, so this can be called every update. False
    /// when the character has no such animation.
    /// </summary>
    [SagaBlock("play animation {clip} at {speed} times speed", Category = "Looks",
        Description = "Plays until you play another. One that does not repeat rests on its last pose.")]
    public bool Play(string clip, float speed = 1) => Choose(AnimationOperation.Keep, clip, speed);

    /// <summary>
    /// Plays <paramref name="clip"/> once, such as "Attack", over whatever the
    /// character does, then goes back to it. Play can be called meanwhile: it
    /// says what comes after.
    /// </summary>
    [SagaBlock("play animation {clip} once at {speed} times speed", Category = "Looks",
        Description = "For a hit, a jump or a wave. Then the character goes back to what it did.")]
    public bool PlayOnce(string clip, float speed = 1) => Choose(AnimationOperation.Once, clip, speed);

    /// <summary>
    /// Plays <paramref name="clip"/> from now on and takes <paramref name="seconds"/>
    /// to change to it, from 0 (at once) to 5. Other changes take the character's
    /// own Change seconds, set in the Inspector.
    /// </summary>
    [SagaBlock("change to animation {clip} in {seconds} seconds", Category = "Looks",
        Description = "0 changes at once. Other changes take the seconds set in the Inspector.")]
    public bool BlendTo(string clip, float seconds = 0.5f)
    {
        if (!Within(seconds, 0, MaxChange, "Use 0 to 5 seconds for a change.")) return false;
        // Already on its way: a shorter time would only cut the next change short.
        if (Ask(AnimationOperation.IsPlaying, clip) <= 0) Ask(AnimationOperation.NextChange, "", seconds);
        return Choose(AnimationOperation.Keep, clip, 1);
    }

    /// <summary>Lets the character go back to the animation chosen in the Inspector.</summary>
    [SagaBlock("go back to the first animation", Category = "Looks",
        Description = "The one chosen in the Inspector.")]
    public void Stop() => Ask(AnimationOperation.Stop);

    /// <summary>The character holds still in the pose it has.</summary>
    [SagaBlock("{~} the animation", Category = "Looks", Family = "animation-pause", Choice = "pause",
        Description = "The character holds still in the pose it has.")]
    public void Pause() => Ask(AnimationOperation.Pause);

    /// <summary>The character moves on from where it was paused.</summary>
    [SagaBlock("{~} the animation", Category = "Looks", Family = "animation-pause", Choice = "resume",
        Description = "The character moves on from where it was paused.")]
    public void Resume() => Ask(AnimationOperation.Resume);

    /// <summary>
    /// How fast all of the character's animations run: 1 as made, 0.5 half as
    /// fast, 10 at most. It stays when another animation plays.
    /// </summary>
    [SagaBlock("set animation speed to {speed} times normal", Category = "Looks",
        Description = "For every animation of this character. 1 is normal, 0 stands still, 10 is the most.")]
    public void SetSpeed(float speed = 1)
    {
        if (Within(speed, 0, MaxSpeed, "Use a speed from 0 to 10.")) Ask(AnimationOperation.Pace, "", speed);
    }

    /// <summary>Whether the character does <paramref name="clip"/> now and it is not over.</summary>
    [SagaBlock("if animation {clip} plays now", Category = "Looks",
        Description = "False once an animation that does not repeat is over.")]
    public bool IsPlaying(string clip) => Ask(AnimationOperation.IsPlaying, clip) > 0;

    /// <summary>
    /// True once each time <paramref name="clip"/> came to its end, for one
    /// played once and one that does not repeat.
    /// </summary>
    [SagaBlock("if animation {clip} has ended", Category = "Looks",
        Description = "True once each time it ends. One that repeats never ends.")]
    public bool Ended(string clip) => Ask(AnimationOperation.Ended, clip) > 0;

    /// <summary>
    /// Whether the animation that plays now is at least <paramref name="percent"/>
    /// percent over, for the moment a sword lands.
    /// </summary>
    [SagaBlock("if the animation is {percent} percent over", Category = "Looks",
        Description = "For the moment a sword lands or a ball leaves the hand.")]
    public bool IsPast(float percent = 50) => percent <= Progress() * 100;

    /// <summary>How much of the animation that plays now is over, from 0 to 1.</summary>
    public float Progress() => (float)(Math.Max(Ask(AnimationOperation.Progress), 0) / ProgressParts);

    private bool Choose(AnimationOperation operation, string clip, float speed)
    {
        if (!float.IsFinite(speed) || speed <= 0 || speed > MaxSpeed)
        {
            Warn("Use an animation speed above 0 and up to 10.");
            return false;
        }
        var answer = Ask(operation, clip, speed);
        if (answer < 0)
            Warn($"This object has no character with an animation called \"{clip}\", and none below it has one. " +
                "Select the character to see its animations in the Inspector.");
        return answer > 0;
    }

    private int Ask(AnimationOperation operation, string clip = "", double value = 1) =>
        script.Context.Host is { } host &&
        host.Animation(operation, script.Context.Self.EntityHandle, clip, value, out var answer) ? answer : 0;

    private bool Within(float value, float least, float most, string otherwise)
    {
        if (value >= least && value <= most) return true;
        Warn(otherwise);
        return false;
    }

    // A behavior may ask every frame; say each thing once.
    private void Warn(string message)
    {
        if (said.Add(message)) script.Context.Log.Warn(message);
    }
}
