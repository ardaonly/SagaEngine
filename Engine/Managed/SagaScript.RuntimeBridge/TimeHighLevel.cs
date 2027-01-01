// SPDX-License-Identifier: MPL-2.0
namespace SagaEngine.Scripting;

public abstract partial class SagaScript
{
    private ScriptClock? clock;

    /// <summary>The scene clock shared by every behavior (com.saga.time).</summary>
    protected ScriptClock Clock => clock ??= new ScriptClock(this);

    /// <summary>Runs instead of OnUpdate while paused. Use for menus and the resume key.</summary>
    public virtual void OnPausedUpdate() { }
}

// Mirrors ScriptClockOperation in ISagaScriptHost.
internal enum ClockOperation { Speed, RealSeconds, SetSpeed, Resume, Freeze }

/// <summary>Controls game time for this scene. In multiplayer the server sets the speed.</summary>
public sealed class ScriptClock
{
    private readonly SagaScript script;
    internal ScriptClock(SagaScript script) => this.script = script;

    private double Read(ClockOperation operation, double fallback) =>
        script.Context.Host is { } host && host.Clock(operation, 0, out var result) ? result : fallback;

    private void Send(ClockOperation operation, double value = 0)
    {
        if (script.Context.Host is { } host && !host.Clock(operation, value, out _) && !warned)
        {
            warned = true;
            script.Context.Log.Warn("Only the server can change game time. Use a speed from 0 to 4 and a positive freeze duration.");
        }
    }
    private bool warned;

    /// <summary>Current speed, including zero during a pause or freeze.</summary>
    public float Speed => (float)Read(ClockOperation.Speed, 1);

    /// <summary>Seconds in this scene before speed changes, including time spent paused.</summary>
    public double RealSeconds => Read(ClockOperation.RealSeconds, 0);

    [SagaBlock("set game speed to {speed} times normal", Category = "Control",
        Description = "1 is normal, 0.5 is half speed, 2 is double. Use 0 to pause. Maximum 4.")]
    public void SetSpeed(float speed = 1) => Send(ClockOperation.SetSpeed, speed);

    [SagaBlock("pause the game", Category = "Control",
        Description = "Stops game time. Use While the game is paused to listen for the resume key.")]
    public void Pause() => Send(ClockOperation.SetSpeed, 0);

    [SagaBlock("resume the game", Category = "Control",
        Description = "Ends a pause or a freeze and returns to the previous speed.")]
    public void Resume() => Send(ClockOperation.Resume);

    [SagaBlock("freeze the game for {seconds} seconds", Category = "Control",
        Description = "Waits real seconds, then returns to the previous speed. Menus and sound keep working.")]
    public void Freeze(float seconds = 1) => Send(ClockOperation.Freeze, seconds);

    [SagaBlock("if the game is paused", Category = "Control",
        Description = "True during a pause or a timed freeze.")]
    public bool IsPaused() => Speed == 0;
}
