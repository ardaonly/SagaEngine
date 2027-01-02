// SPDX-License-Identifier: MPL-2.0
namespace SagaEngine.Scripting;

// No process-wide registry or GameObject from another script's host context.
// A package clone's whole subtree is marked before its first OnCreate.
internal sealed class CloneScene
{
    private readonly Dictionary<long, CloneMember> nodes = new();
    private readonly List<CloneMember> roots = new();

    internal CloneMember? Find(long node) => nodes.GetValueOrDefault(node);

    internal void Add(CloneMember item)
    {
        roots.Add(item);
        for (int i = 0; i < item.Width; i++) nodes.Add(item.Root + i, item);
    }

    internal void Forget(CloneMember item)
    {
        if (item.Removed) return;
        item.Removed = true;
        roots.Remove(item);
        for (int i = 0; i < item.Width; i++) nodes.Remove(item.Root + i);
        item.Family.Retire(item.Root);
        item.Clip = null;
    }

    internal bool Fits(NativeScriptHost host, CloneFamily family, CloneKind kind, int count)
    {
        int familySize = 0, sameKind = 0;
        for (int i = roots.Count - 1; i >= 0; --i)
        {
            var item = roots[i];
            if (!host.EntityExists(item.Root)) { Forget(item); continue; }
            if (item.Family == family) familySize++;
            if (item.Kind == kind) sameKind++;
        }
        int limit = kind switch { CloneKind.Body => 128, CloneKind.Echo => 16, _ => 256 };
        return familySize + count <= 32 && sameKind + count <= limit;
    }
}

internal enum CloneKind { Body, Image, Echo }
internal enum CloneMotion { Free, Orbit, Spiral, Trail, Mirror, Wedge, Draw, Loop, Reverse, Once }

internal sealed class CloneFamily
{
    internal CloneFamily(long owner) => Owner = controlled = pending = owner;

    internal readonly long Owner;
    private long controlled, pending, requestTick = -1;
    internal long Control
    {
        get
        {
            if (requestTick != NetHub.Instance.Tick) controlled = pending;
            return controlled;
        }
        set
        {
            // A transfer cannot give two bodies the same button press.
            _ = Control;
            pending = value;
            requestTick = NetHub.Instance.Tick;
        }
    }

    internal void Retire(long root)
    {
        if (pending == root) Control = Owner;
    }
    internal int LastNumber;
    internal int Depth = 1;
}

internal sealed class CloneMember
{
    internal CloneMember(GameObject body, int width, CloneKind kind, string group,
        CloneFamily family, long source, long original, int generation, int slot)
    {
        Body = body;
        Root = body.EntityHandle;
        Width = width;
        Kind = kind;
        Group = group;
        Family = family;
        Source = source;
        Original = original;
        Generation = generation;
        Slot = slot;
        Number = ++family.LastNumber;
    }

    internal readonly GameObject Body;
    internal readonly long Root, Source, Original;
    internal readonly int Width, Generation, Slot, Number;
    internal readonly CloneFamily Family;
    internal readonly CloneKind Kind;
    internal readonly string Group;
    internal readonly Dictionary<string, float> Values = new(StringComparer.Ordinal);
    internal bool Removed;
    internal CloneMotion Motion;
    internal float Parameter;
    internal int Index, Total;
    internal Vector3 From, To;
    internal double Started;
    internal GameObject Pivot = GameObject.Invalid;
    internal double Age, Expires = double.PositiveInfinity;
    internal CloneClip? Clip;
    internal bool LinkedColor;
    internal long SignalId;
    internal string Signal = "";
    internal readonly Queue<(double At, string Message)> Pending = new();
}

internal readonly record struct ClonePose(double At, Vector3 Position, Vector3 Rotation)
{
    internal static ClonePose Read(GameObject obj, double at) => new(at, obj.Position, obj.Rotation);

    internal static ClonePose Between(ClonePose a, ClonePose b, double time)
    {
        if (time <= a.At || b.At <= a.At) return a;
        if (time >= b.At) return b;
        var t = (float)((time - a.At) / (b.At - a.At));
        static float Turn(float from, float to, float mix) =>
            from + MathF.IEEERemainder(to - from, 360f) * mix;
        return new(time, Vector3.Lerp(a.Position, b.Position, t),
            new Vector3(Turn(a.Rotation.X, b.Rotation.X, t), Turn(a.Rotation.Y, b.Rotation.Y, t),
                Turn(a.Rotation.Z, b.Rotation.Z, t)));
    }
}

// One rolling tape per recording behavior. Trail followers only read it.
// Freeze a chronological slice for each independent echo, with no per-tick allocation.
internal sealed class CloneClip
{
    private readonly ClonePose[] samples;
    private int head, count;
    internal readonly float Duration;
    internal double End => count == 0 ? 0 : At(count - 1).At;

    internal CloneClip(float seconds)
    {
        Duration = seconds;
        samples = new ClonePose[(int)Math.Ceiling(seconds * 120) + 3];
    }

    private ClonePose At(int i) => samples[(head + i) % samples.Length];

    internal void Append(ClonePose pose)
    {
        if (count > 0 && pose.At <= End)
        {
            samples[(head + count - 1) % samples.Length] = pose;
            return;
        }
        // Keep the sample immediately before the cut for interpolation.
        while (count > 1 && (At(1).At <= pose.At - Duration || count == samples.Length))
        {
            head = (head + 1) % samples.Length;
            --count;
        }
        samples[(head + count++) % samples.Length] = pose;
    }

    internal CloneClip Slice(float seconds)
    {
        var clip = new CloneClip(seconds);
        double start = End - seconds;
        clip.Append(Sample(start) with { At = start });
        for (int i = 0; i < count; ++i)
            if (At(i).At > start) clip.Append(At(i));
        return clip;
    }

    // Resample by distance: a pause in the pilot's path must not put half
    // the swarm at one point. Allocation is per drawing, never per tick.
    internal Vector3[] Points(int amount)
    {
        var distances = new float[count];
        for (int i = 1; i < count; ++i)
            distances[i] = distances[i - 1] + Vector3.Distance(At(i - 1).Position, At(i).Position);
        float length = distances[^1];
        if (!float.IsFinite(length) || length < 0.0001f) return [];
        var points = new Vector3[amount];
        bool closed = Vector3.Distance(At(0).Position, At(count - 1).Position) < length * 0.01f;
        int segment = 1;
        for (int i = 0; i < amount; ++i)
        {
            float distance = amount == 1 ? length / 2 : length * ((float)i / (closed ? amount : amount - 1));
            while (segment < count - 1 && distances[segment] < distance) ++segment;
            float span = distances[segment] - distances[segment - 1];
            float t = span > 0 ? (distance - distances[segment - 1]) / span : 0;
            points[i] = Vector3.Lerp(At(segment - 1).Position, At(segment).Position, t);
        }
        return points;
    }

    internal ClonePose Sample(double when)
    {
        if (count == 0) return default;
        if (when <= At(0).At) return At(0);
        if (when >= End) return At(count - 1);
        int left = 0, right = count - 1;
        while (right - left > 1)
        {
            int mid = (left + right) / 2;
            if (At(mid).At <= when) left = mid;
            else right = mid;
        }
        return ClonePose.Between(At(left), At(right), when);
    }
}
