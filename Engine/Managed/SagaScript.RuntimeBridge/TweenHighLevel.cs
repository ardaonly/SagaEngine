// SPDX-License-Identifier: MPL-2.0
using System.Numerics;
using Curves = SagaEngine.Scripting.Ease;

namespace SagaEngine.Scripting;

public abstract partial class SagaScript
{
    private ScriptTween? tween;

    /// <summary>Animate this object over game time (com.saga.tween).</summary>
    protected ScriptTween Tween => tween ??= new ScriptTween(this);

    internal void StopTweens() => tween?.StopAll();
}

/// <summary>How quickly a tween moves through each leg of its journey.</summary>
public enum TweenEase { Linear, In, Out, InOut }

internal enum TweenChannel { Position, Rotation, Scale, Alpha, Number }

/// <summary>One running or finished tween. Configure it when starting it, or keep it to pause or stop it later.</summary>
public sealed class TweenHandle
{
    internal readonly TweenChannel Channel;
    internal readonly Vector4 From;
    internal readonly Vector4 To;
    internal readonly bool Relative;
    private readonly double seconds;
    private double elapsed;
    private int cycles = 1;
    private bool pingPong;
    private TweenEase easing;
    private bool stopped;

    internal TweenHandle(TweenChannel channel, Vector4 from, Vector4 to, float duration, bool relative)
    {
        Channel = channel;
        From = from;
        To = to;
        Relative = relative;
        seconds = duration;
    }

    /// <summary>True only after reaching the end naturally.</summary>
    public bool IsComplete { get; private set; }
    public bool IsPaused { get; private set; }
    public bool IsPlaying => !stopped && !IsComplete && !IsPaused;

    /// <summary>The eased fraction of the trip, from zero to one and back on a return leg.</summary>
    public float Progress { get; private set; }

    /// <summary>The animated value of a tween started with Tween.Number.</summary>
    public float Value => float.Lerp(From.X, To.X, Progress);

    /// <summary>Choose a speed curve. The default is linear.</summary>
    public TweenHandle Ease(TweenEase curve)
    {
        easing = curve;
        return this;
    }

    /// <summary>Add a return trip of the same duration to each cycle.</summary>
    public TweenHandle PingPong()
    {
        pingPong = true;
        return this;
    }

    /// <summary>Play this many cycles in total. Zero repeats until stopped.</summary>
    public TweenHandle Loop(int cycles = 0)
    {
        if (cycles >= 0) this.cycles = cycles;
        return this;
    }

    public void Pause() { if (IsPlaying) IsPaused = true; }
    public void Resume() => IsPaused = false;

    /// <summary>Cancel without changing the current value.</summary>
    public void Stop()
    {
        IsPaused = false;
        stopped = true;
    }

    internal void Failed()
    {
        IsComplete = false;
        Stop();
    }

    internal void Advance(float delta)
    {
        elapsed += delta;
        // Reduce a long frame to a single sample, even when it crosses many turns.
        var period = seconds * (pingPong ? 2 : 1);
        IsComplete = seconds == 0 || (cycles > 0 && elapsed >= period * cycles);
        var phase = IsComplete ? (pingPong ? 0 : 1) : elapsed % period / seconds;
        var t = (float)(phase > 1 ? 2 - phase : phase);
        Progress = easing switch
        {
            TweenEase.In => Curves.InQuad(t),
            TweenEase.Out => Curves.OutQuad(t),
            TweenEase.InOut => Curves.SmoothStep(t),
            _ => t,
        };
    }
}

/// <summary>Start timed changes on the object that owns this behavior. Each property can move independently.</summary>
public sealed class ScriptTween
{
    private readonly SagaScript script;
    private readonly List<TweenHandle> active = [];
    private TweenHandle? last;

    internal ScriptTween(SagaScript script) => this.script = script;

    /// <summary>Move to a local position in meters.</summary>
    [SagaBlock("glide to x {x} y {y} z {z} in {seconds} seconds", Category = "Motion")]
    public TweenHandle MoveTo(float x = 0, float y = 1, float z = 0, float seconds = 1) =>
        Start(TweenChannel.Position, new(x, y, z, 0), seconds);

    /// <summary>Travel this far from the current local position.</summary>
    [SagaBlock("glide by x {x} y {y} z {z} in {seconds} seconds", Category = "Motion")]
    public TweenHandle MoveBy(float x = 0, float y = 1, float z = 0, float seconds = 1) =>
        Start(TweenChannel.Position, new(x, y, z, 0), seconds, relative: true);

    /// <summary>Turn to the given angles in degrees along the shortest arc.</summary>
    [SagaBlock("turn to x {x} y {y} z {z} degrees in {seconds} seconds", Category = "Motion")]
    public TweenHandle RotateTo(float x = 0, float y = 90, float z = 0, float seconds = 1)
    {
        var q = Rotations.FromEuler(new Vector3(x, y, z));
        return Start(TweenChannel.Rotation, new(q.X, q.Y, q.Z, q.W), seconds);
    }

    /// <summary>Turn through an offset in local degrees, including whole turns.</summary>
    [SagaBlock("turn by x {x} y {y} z {z} degrees in {seconds} seconds", Category = "Motion")]
    public TweenHandle RotateBy(float x = 0, float y = 360, float z = 0, float seconds = 1) =>
        Start(TweenChannel.Rotation, new(x, y, z, 0), seconds, relative: true);

    /// <summary>Change local scale multipliers on all three axes.</summary>
    [SagaBlock("scale to x {x} y {y} z {z} in {seconds} seconds", Category = "Motion")]
    public TweenHandle ScaleTo(float x = 2, float y = 2, float z = 2, float seconds = 1) =>
        Start(TweenChannel.Scale, new(x, y, z, 0), seconds);

    /// <summary>Fade the object's tint to an opacity from zero to one, preserving its color.</summary>
    [SagaBlock("fade to opacity {opacity} in {seconds} seconds", Category = "Looks")]
    public TweenHandle FadeTo(float opacity = 0.5f, float seconds = 1) =>
        Start(TweenChannel.Alpha, new(opacity, 0, 0, 0), seconds);

    [SagaBlock("fade in over {seconds} seconds", Category = "Looks")]
    public TweenHandle FadeIn(float seconds = 1) => FadeTo(1, seconds);

    [SagaBlock("fade out over {seconds} seconds", Category = "Looks")]
    public TweenHandle FadeOut(float seconds = 1) => FadeTo(0, seconds);

    /// <summary>Animate a number for a bar, counter or other effect. Read the handle's Value each update.</summary>
    public TweenHandle Number(float from, float to, float seconds) =>
        Start(TweenChannel.Number, new(to, 0, 0, 0), seconds, number: from);

    [SagaBlock("smooth the start and end of the last tween", Category = "Motion")]
    public void SmoothLast() => last?.Ease(TweenEase.InOut);

    [SagaBlock("bring the last tween back to its start", Category = "Motion")]
    public void PingPongLast() => last?.PingPong();

    [SagaBlock("repeat the last tween forever", Category = "Motion")]
    public void LoopLast() => last?.Loop();

    [SagaBlock("if a tween is playing", Category = "Motion")]
    public bool IsPlaying() => active.Exists(static item => item.IsPlaying);

    [SagaBlock("pause all my tweens", Category = "Motion")]
    public void PauseAll()
    {
        foreach (var item in active) item.Pause();
    }

    [SagaBlock("resume all my tweens", Category = "Motion")]
    public void ResumeAll()
    {
        foreach (var item in active) item.Resume();
    }

    [SagaBlock("stop all my tweens", Category = "Motion")]
    public void StopAll()
    {
        foreach (var item in active) item.Stop();
        active.Clear();
        last = null;
    }

    private TweenHandle Start(TweenChannel channel, Vector4 to, float seconds, bool relative = false, float number = 0)
    {
        var valid = Read(channel, number, out var from);
        if (relative && channel == TweenChannel.Position) to += from;
        if (channel == TweenChannel.Alpha && float.IsFinite(to.X)) to.X = Math.Clamp(to.X, 0, 1);
        var item = new TweenHandle(channel, from, to, seconds, relative);
        last = item;
        if (!valid || !float.IsFinite(seconds) || seconds < 0 || !Finite(from) || !Finite(to))
        {
            item.Stop();
            return item;
        }
        // Sample the current pose before replacing the old motion. Number
        // tweens have their own values and never compete with each other.
        if (channel != TweenChannel.Number)
        {
            for (var i = active.Count - 1; i >= 0; --i)
            {
                if (active[i].Channel != channel) continue;
                active[i].Stop();
                active.RemoveAt(i);
            }
        }
        if (seconds == 0) Apply(item, 0);
        else active.Add(item);
        return item;
    }

    private static bool Finite(Vector4 v) => float.IsFinite(v.X) && float.IsFinite(v.Y)
        && float.IsFinite(v.Z) && float.IsFinite(v.W);

    private bool Read(TweenChannel channel, float number, out Vector4 from)
    {
        from = default;
        if (channel == TweenChannel.Number)
        {
            from.X = number;
            return true;
        }
        var self = script.Context.Self;
        if (channel == TweenChannel.Position)
        {
            if (!self.TryGetPosition(out var p)) return false;
            from = new(p.X, p.Y, p.Z, 0);
            return true;
        }
        var property = channel switch
        {
            TweenChannel.Rotation => EntityVectorProperty.Rotation,
            TweenChannel.Scale => EntityVectorProperty.Scale,
            _ => EntityVectorProperty.Color,
        };
        if (script.Context.Host is not { } host ||
            !host.TryGetEntityVector(self.EntityHandle, property, out var x, out var y, out var z, out var w))
            return false;
        from = channel == TweenChannel.Alpha ? new(w, 0, 0, 0) : new(x, y, z, w);
        return true;
    }

    internal void Advance(float delta)
    {
        if (!float.IsFinite(delta) || delta <= 0) return;
        for (var i = active.Count - 1; i >= 0; --i)
        {
            var item = active[i];
            if (item.IsPaused) continue;
            if (item.IsPlaying) Apply(item, delta);
            if (!item.IsPlaying) active.RemoveAt(i);
        }
    }

    private void Apply(TweenHandle item, float delta)
    {
        item.Advance(delta);
        if (item.Channel != TweenChannel.Number && !WritePose(item)) item.Failed();
    }

    private bool WritePose(TweenHandle item)
    {
        var self = script.Context.Self;
        var a = item.From;
        var b = item.To;
        var t = item.Progress;
        var host = script.Context.Host;
        if (host is null) return false;
        switch (item.Channel)
        {
            case TweenChannel.Position:
                var p = Vector4.Lerp(a, b, t);
                return self.TrySetPosition(p.X, p.Y, p.Z);
            case TweenChannel.Rotation:
                var start = new Quaternion(a.X, a.Y, a.Z, a.W);
                Quaternion q;
                if (item.Relative)
                {
                    // Sample from the original pose, not the previous frame. This
                    // preserves full turns and keeps loops from accumulating drift.
                    var turn = Rotations.FromEuler(new Vector3(b.X, b.Y, b.Z) * t);
                    q = start * new Quaternion(turn.X, turn.Y, turn.Z, turn.W);
                }
                else q = Quaternion.Slerp(start, new(b.X, b.Y, b.Z, b.W), t);
                return host.TrySetEntityVector(self.EntityHandle, EntityVectorProperty.Rotation, q.X, q.Y, q.Z, q.W);
            case TweenChannel.Scale:
                var s = Vector4.Lerp(a, b, t);
                return host.TrySetEntityVector(self.EntityHandle, EntityVectorProperty.Scale, s.X, s.Y, s.Z, 0);
            default:
                // Another effect may change RGB while the fade runs.
                return host.TryGetEntityVector(self.EntityHandle, EntityVectorProperty.Color,
                    out var r, out var g, out var blue, out _) &&
                    host.TrySetEntityVector(self.EntityHandle, EntityVectorProperty.Color, r, g, blue, item.Value);
        }
    }
}
