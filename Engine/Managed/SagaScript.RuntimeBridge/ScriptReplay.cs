// SPDX-License-Identifier: MPL-2.0
namespace SagaEngine.Scripting;

// Must match CSharpScriptHostReplay.cpp.
internal enum ReplayOperation { Begin, Append, Sample, Clear }

/// <summary>
/// One in-memory motion take per behavior. A ghost is an explicitly authored
/// visual object with the same parent. Use a target without physics or scripts.
/// Times are seconds. Playback holds the last pose until Stop or Clear.
/// </summary>
public sealed class ScriptReplay
{
    private enum Mode { Idle, Recording, Playing, Paused, Finished }
    private readonly ScriptContext context;
    private readonly float[] original = new float[10];
    private bool originalVisible;
    private long parent, target;
    private Mode mode;
    private double cursorMs;
    private uint lastMs;
    internal uint Version { get; private set; }

    internal ScriptReplay(ScriptContext context) => this.context = context;

    public bool HasRecording { get; private set; }
    public bool IsRecording => mode == Mode.Recording;
    public bool IsPlaying => mode == Mode.Playing;
    public bool IsPaused => mode == Mode.Paused;
    public bool AtEnd() => mode == Mode.Finished;
    public float Duration => lastMs / 1000f;
    public float Time => (float)(cursorMs / 1000.0);

    /// <summary>Start a new take with the current local pose. A failed start keeps the previous take.</summary>
    public bool StartRecording()
    {
        var host = context.Host;
        var self = context.Self.EntityHandle;
        Span<float> pose = stackalloc float[10];
        if (IsRecording || host is null || !host.TryReadParent(self, out var sourceParent) ||
            !Read(host, self, pose) || !host.ReplayPose(ReplayOperation.Begin, 0, pose)) return false;
        Stop();
        parent = sourceParent;
        lastMs = 0;
        HasRecording = true;
        mode = Mode.Recording;
        return true;
    }

    public bool StopRecording()
    {
        if (!IsRecording) return false;
        mode = Mode.Idle;
        cursorMs = lastMs;
        ++Version;
        return true;
    }

    /// <summary>Start at zero. Only offline games and the server may drive a scene ghost.</summary>
    public bool Play(string ghost)
    {
        var host = context.Host;
        if (host is null || !HasRecording || IsRecording || string.IsNullOrWhiteSpace(ghost) ||
            !ScriptGame.Instance.IsServer) return false;
        var id = context.World.Find(ghost).EntityHandle;
        if (id == 0 || id == context.Self.EntityHandle || !CanPresent(host, id)) return false;
        if (target != id)
        {
            Span<float> before = stackalloc float[10];
            if (!Read(host, id, before) || !host.TryGetEntityVisible(id, out var visible)) return false;
            Stop();
            before.CopyTo(original);
            originalVisible = visible;
            target = id;
        }
        ++Version;
        mode = Mode.Playing;
        return Present(0);
    }

    public bool Pause()
    {
        if (!IsPlaying) return false;
        mode = Mode.Paused;
        ++Version;
        return true;
    }

    public bool Resume()
    {
        if (!IsPaused) return false;
        mode = Mode.Playing;
        ++Version;
        return true;
    }

    /// <summary>Seek a playing, paused or completed ghost. Seeking back from the end pauses it.</summary>
    public bool Seek(float seconds)
    {
        if (target == 0 || !float.IsFinite(seconds) || seconds < 0 || seconds > Duration) return false;
        ++Version;
        if (AtEnd()) mode = Mode.Paused;
        return Present(seconds == Duration ? lastMs : seconds * 1000.0);
    }

    /// <summary>Release the target and restore its authored pose and visibility if still available.</summary>
    public void Stop()
    {
        if (target != 0 && context.Host is { } host && CanPresent(host, target))
            Write(host, target, original, originalVisible);
        target = 0;
        cursorMs = 0;
        mode = Mode.Idle;
        ++Version;
    }

    public void Clear()
    {
        Stop();
        context.Host?.ReplayPose(ReplayOperation.Clear, 0, Span<float>.Empty);
        HasRecording = false;
        lastMs = 0;
    }

    internal void Advance(float delta)
    {
        if (!float.IsFinite(delta) || delta <= 0) return;
        var next = cursorMs + delta * 1000.0;
        if (IsPlaying) Present(Math.Min(next, lastMs));
        else if (IsRecording)
        {
            var tick = Math.Round(next);
            if (tick <= lastMs) { cursorMs = next; return; }
            var host = context.Host;
            var self = context.Self.EntityHandle;
            Span<float> pose = stackalloc float[10];
            if (host is null || !host.TryReadParent(self, out var current) || current != parent ||
                !Read(host, self, pose) || !host.ReplayPose(ReplayOperation.Append, tick, pose))
            {
                StopRecording();
                return;
            }
            lastMs = (uint)tick;
            cursorMs = next;
        }
    }

    private bool CanPresent(NativeScriptHost host, long id) =>
        ScriptGame.Instance.IsServer && host.NetOwner(id) == 0 && host.EntityExists(id) &&
        host.TryReadParent(id, out var current) && current == parent;

    private bool Present(double at)
    {
        Span<float> pose = stackalloc float[10];
        if (context.Host is not { } host || !CanPresent(host, target) ||
            !host.ReplayPose(ReplayOperation.Sample, at, pose) || !Write(host, target, pose, true))
        {
            Stop();
            return false;
        }
        cursorMs = at;
        if (at >= lastMs) mode = Mode.Finished;
        return true;
    }

    private static bool Read(NativeScriptHost host, long id, Span<float> pose)
    {
        if (!host.TryGetPosition(id, out var p)) return false;
        pose[0] = p.X; pose[1] = p.Y; pose[2] = p.Z;
        return host.TryGetEntityVector(id, EntityVectorProperty.Rotation,
                   out pose[3], out pose[4], out pose[5], out pose[6]) &&
               host.TryGetEntityVector(id, EntityVectorProperty.Scale,
                   out pose[7], out pose[8], out pose[9], out _);
    }

    private static bool Write(NativeScriptHost host, long id, ReadOnlySpan<float> p, bool visible) =>
        host.TrySetPosition(id, p[0], p[1], p[2]) &&
        host.TrySetEntityVector(id, EntityVectorProperty.Rotation, p[3], p[4], p[5], p[6]) &&
        host.TrySetEntityVector(id, EntityVectorProperty.Scale, p[7], p[8], p[9], 0) &&
        host.TrySetEntityVisible(id, visible);
}
