// SPDX-License-Identifier: MPL-2.0
/// @file PhysicsLowLevel.cs
/// @brief com.saga.physics low level: many bodies per engine call, layers, sleep.
///
/// The high level (ScriptPhysics) does one whole thing per call. This level
/// hands over the parts: a list of bodies, one engine call for all of them,
/// and results written into arrays the game keeps. Pushing 500 bodies is one
/// call instead of 500, and a game that keeps its BodyList and its arrays
/// between frames allocates nothing while it plays.
///
/// As in the high level, changes apply only to bodies this machine runs
/// (all of them offline); reads and queries see every body.

namespace SagaEngine.Scripting;

/// <summary>Collision layers as bits: a body is on some layers and collides with some.</summary>
public static class PhysicsLayers
{
    /// <summary>Every layer.</summary>
    public const uint All = uint.MaxValue;

    /// <summary>No layer: such a body collides with nothing.</summary>
    public const uint None = 0;

    /// <summary>The layer numbered <paramref name="number"/>, 0 to 31, as a bit.</summary>
    public static uint Layer(int number) =>
        (uint)number < 32 ? 1u << number : throw new ArgumentOutOfRangeException(nameof(number));
}

/// <summary>
/// A list of bodies that is kept and filled again, so finding and pushing
/// bodies each frame allocates nothing once it is big enough.
/// </summary>
public sealed class BodyList
{
    private long[] handles;
    private NativeScriptHost? host;

    /// <summary>A list with room for <paramref name="capacity"/> bodies before it grows.</summary>
    public BodyList(int capacity = 64)
    {
        handles = new long[Math.Max(1, capacity)];
    }

    /// <summary>How many bodies are in the list.</summary>
    public int Count { get; private set; }

    /// <summary>How many bodies fit before the list has to grow.</summary>
    public int Capacity => handles.Length;

    /// <summary>The body at <paramref name="index"/>; a miss in a ray list is an object that is not valid.</summary>
    public GameObject this[int index] => (uint)index < (uint)Count
        ? new GameObject(host, handles[index])
        : throw new ArgumentOutOfRangeException(nameof(index));

    /// <summary>Empties the list and keeps its room.</summary>
    public void Clear() => Count = 0;

    /// <summary>Adds one body, growing the list when it is full.</summary>
    public void Add(GameObject body)
    {
        ArgumentNullException.ThrowIfNull(body);
        host ??= body.Host;
        if (Count == handles.Length) Array.Resize(ref handles, handles.Length * 2);
        handles[Count++] = body.EntityHandle;
    }

    /// <summary>Adds every object a query found, such as <c>Query&lt;Enemy&gt;()</c>.</summary>
    public void AddAll(EntityQuery query)
    {
        ArgumentNullException.ThrowIfNull(query);
        host ??= query.Host;
        var found = query.Handles;
        Reserve(Count + found.Length);
        found.CopyTo(handles.AsSpan(Count));
        Count += found.Length;
    }

    internal ReadOnlySpan<long> Handles => handles.AsSpan(0, Count);

    /// <summary>Room for the list's whole length, written by an engine call that then sets the count.</summary>
    internal Span<long> Room => handles;

    internal void Reserve(int capacity)
    {
        if (capacity > handles.Length) Array.Resize(ref handles, Math.Max(capacity, handles.Length * 2));
    }

    internal void SetFilled(NativeScriptHost? from, int count)
    {
        host ??= from;
        Count = Math.Clamp(count, 0, handles.Length);
    }
}

/// <summary>
/// One ray's result in <see cref="ScriptBodies.Raycast"/>. The body it struck is
/// at the same index in the BodyList passed with the rays.
/// </summary>
public readonly record struct RayResult(bool Hit, Vector3 Point, Vector3 Normal, float Distance);

/// <summary>
/// Physics for many bodies at once, reached from a behavior as <c>Bodies</c>.
/// Part of the com.saga.physics package. Each call returns how many bodies it
/// worked on; bodies without a RigidBody are skipped.
/// </summary>
public sealed class ScriptBodies
{
    private readonly SagaScript script;
    private long[] owned = new long[64];
    private Vector3[] ownedValues = new Vector3[64];
    private long[] rayEntities = new long[64];
    private float[] rayValues = new float[64 * 7];

    internal ScriptBodies(SagaScript script)
    {
        this.script = script;
    }

    private GameObject Self => script.Context.Self;

    private NativeScriptHost? Host => Self.Host;

    // ─── Many bodies in one call ───────────────────────────────────────────

    /// <summary>Pushes every body in the list with the same steady force, in newtons, for this frame.</summary>
    [SagaBlock("add force {force} to every body in {bodies}", Category = "Physics", Level = BlockLevel.Low,
        Description = "One engine call for the whole list.")]
    public int AddForce(BodyList bodies, Vector3 force) => Apply(bodies, PhysicsBatchKind.Force, force);

    /// <summary>Pushes body i with <paramref name="forces"/>[i], in newtons, for this frame.</summary>
    public int AddForce(BodyList bodies, ReadOnlySpan<Vector3> forces) => Apply(bodies, PhysicsBatchKind.Force, forces);

    /// <summary>Gives every body in the list the same sudden push, in newton-seconds.</summary>
    [SagaBlock("add impulse {impulse} to every body in {bodies}", Category = "Physics", Level = BlockLevel.Low,
        Description = "One engine call for the whole list.")]
    public int AddImpulse(BodyList bodies, Vector3 impulse) => Apply(bodies, PhysicsBatchKind.Impulse, impulse);

    /// <summary>Gives body i the push <paramref name="impulses"/>[i], in newton-seconds.</summary>
    public int AddImpulse(BodyList bodies, ReadOnlySpan<Vector3> impulses) =>
        Apply(bodies, PhysicsBatchKind.Impulse, impulses);

    /// <summary>Twists every body in the list the same way, in newton-meters, for this frame.</summary>
    [SagaBlock("add torque {torque} to every body in {bodies}", Category = "Physics", Level = BlockLevel.Low,
        Description = "One engine call for the whole list.")]
    public int AddTorque(BodyList bodies, Vector3 torque) => Apply(bodies, PhysicsBatchKind.Torque, torque);

    /// <summary>Twists body i with <paramref name="torques"/>[i], in newton-meters, for this frame.</summary>
    public int AddTorque(BodyList bodies, ReadOnlySpan<Vector3> torques) => Apply(bodies, PhysicsBatchKind.Torque, torques);

    /// <summary>Sets every body in the list moving at the same velocity, in meters per second.</summary>
    [SagaBlock("set velocity of every body in {bodies} to {velocity}", Category = "Physics", Level = BlockLevel.Low,
        Description = "One engine call for the whole list.")]
    public int SetVelocity(BodyList bodies, Vector3 velocity) => Apply(bodies, PhysicsBatchKind.SetVelocity, velocity);

    /// <summary>Sets body i moving at <paramref name="velocities"/>[i], in meters per second.</summary>
    public int SetVelocity(BodyList bodies, ReadOnlySpan<Vector3> velocities) =>
        Apply(bodies, PhysicsBatchKind.SetVelocity, velocities);

    /// <summary>Sets body i spinning at <paramref name="degreesPerSecond"/>[i] around X, Y and Z.</summary>
    public int SetAngularVelocity(BodyList bodies, ReadOnlySpan<Vector3> degreesPerSecond)
    {
        ArgumentNullException.ThrowIfNull(bodies);
        var count = Math.Min(bodies.Count, degreesPerSecond.Length);
        var rented = System.Buffers.ArrayPool<Vector3>.Shared.Rent(Math.Max(1, count));
        try
        {
            for (var index = 0; index < count; ++index) rented[index] = degreesPerSecond[index] * (MathF.PI / 180f);
            return Apply(bodies, PhysicsBatchKind.SetAngularVelocity, rented.AsSpan(0, count));
        }
        finally
        {
            System.Buffers.ArrayPool<Vector3>.Shared.Return(rented);
        }
    }

    /// <summary>
    /// Writes each body's velocity, in meters per second, into
    /// <paramref name="into"/> at the same index; a body without a RigidBody
    /// reads zero. Returns how many had one.
    /// </summary>
    public int ReadVelocities(BodyList bodies, Span<Vector3> into)
    {
        ArgumentNullException.ThrowIfNull(bodies);
        if (into.Length < bodies.Count) throw new ArgumentException("The array is shorter than the list.", nameof(into));
        return Math.Max(0, Host?.PhysicsRead(bodies.Handles, angular: false, into) ?? 0);
    }

    /// <summary>Like <see cref="ReadVelocities"/> for spin, in degrees per second around X, Y and Z.</summary>
    public int ReadAngularVelocities(BodyList bodies, Span<Vector3> into)
    {
        ArgumentNullException.ThrowIfNull(bodies);
        if (into.Length < bodies.Count) throw new ArgumentException("The array is shorter than the list.", nameof(into));
        var found = Host?.PhysicsRead(bodies.Handles, angular: true, into) ?? 0;
        for (var index = 0; index < bodies.Count; ++index) into[index] *= 180f / MathF.PI;
        return Math.Max(0, found);
    }

    // ─── Queries ───────────────────────────────────────────────────────────

    /// <summary>
    /// Casts one ray per origin, all in one call. Ray i starts at
    /// <paramref name="origins"/>[i] and goes along <paramref name="directions"/>[i];
    /// its result goes to <paramref name="results"/>[i] and the body it struck
    /// to <paramref name="struck"/>[i]. Only bodies on <paramref name="layers"/>
    /// are hit, and this object is passed through. Returns how many rays hit.
    /// </summary>
    public int Raycast(ReadOnlySpan<Vector3> origins, ReadOnlySpan<Vector3> directions, float maxDistance,
        Span<RayResult> results, BodyList struck, uint layers = PhysicsLayers.All)
    {
        ArgumentNullException.ThrowIfNull(struck);
        var count = origins.Length;
        if (directions.Length < count || results.Length < count)
            throw new ArgumentException("Every ray needs a direction and a place for its result.");
        var host = Host;
        struck.Reserve(count);
        if (host is null || count == 0)
        {
            results[..count].Clear();
            struck.SetFilled(host, 0);
            return 0;
        }
        if (rayEntities.Length < count)
        {
            rayEntities = new long[Math.Max(count, rayEntities.Length * 2)];
            rayValues = new float[rayEntities.Length * 7];
        }
        var hits = host.RaycastBatch(origins, directions, maxDistance, layers, Self.EntityHandle,
            rayEntities, rayValues);
        var room = struck.Room;
        for (var index = 0; index < count; ++index)
        {
            var entity = hits < 0 ? 0 : rayEntities[index];
            room[index] = entity;
            var v = rayValues.AsSpan(7 * index, 7);
            results[index] = entity == 0
                ? default
                : new RayResult(true, new Vector3(v[0], v[1], v[2]), new Vector3(v[3], v[4], v[5]), v[6]);
        }
        struck.SetFilled(host, count);
        return Math.Max(0, hits);
    }

    /// <summary>
    /// Fills <paramref name="into"/> with the bodies within
    /// <paramref name="radius"/> meters of <paramref name="centre"/> on
    /// <paramref name="layers"/>, without growing it: a full list keeps the
    /// first ones found. Returns how many there are in all, so a bigger list
    /// can be made once. This object is left out.
    /// </summary>
    public int OverlapSphere(Vector3 centre, float radius, BodyList into, uint layers = PhysicsLayers.All)
    {
        ArgumentNullException.ThrowIfNull(into);
        var host = Host;
        var total = host?.OverlapSphere(centre, radius, layers, Self.EntityHandle, into.Room) ?? 0;
        into.SetFilled(host, Math.Max(0, total));
        return Math.Max(0, total);
    }

    /// <summary>Fills <paramref name="into"/> with the bodies within <paramref name="radius"/> meters of this object.</summary>
    [SagaBlock("find bodies within {radius} meters into {into}", Category = "Physics", Level = BlockLevel.Low,
        Description = "Fills a BodyList without making a new one; this object is left out.")]
    public int FindNear(float radius, BodyList into) => OverlapSphere(Self.WorldPosition, radius, into);

    // ─── One body in detail ────────────────────────────────────────────────

    /// <summary>Pushes this object with <paramref name="force"/> newtons at a world point, so it also turns.</summary>
    [SagaBlock("add force {force} at point {point}", Category = "Physics", Level = BlockLevel.Low,
        Description = "Pushing off center makes the object spin.")]
    public bool AddForceAtPoint(Vector3 force, Vector3 point) => AddForceAtPoint(Self, force, point);

    /// <summary>Pushes <paramref name="body"/> with <paramref name="force"/> newtons at a world point.</summary>
    public bool AddForceAtPoint(GameObject body, Vector3 force, Vector3 point) =>
        Writable(body) && Host!.TryApplyAtPoint(body.EntityHandle, impulse: false, force, point);

    /// <summary>Gives this object a sudden push at a world point, in newton-seconds, so it also turns.</summary>
    [SagaBlock("add impulse {impulse} at point {point}", Category = "Physics", Level = BlockLevel.Low,
        Description = "A hit off center makes the object spin.")]
    public bool AddImpulseAtPoint(Vector3 impulse, Vector3 point) => AddImpulseAtPoint(Self, impulse, point);

    /// <summary>Gives <paramref name="body"/> a sudden push at a world point, in newton-seconds.</summary>
    public bool AddImpulseAtPoint(GameObject body, Vector3 impulse, Vector3 point) =>
        Writable(body) && Host!.TryApplyAtPoint(body.EntityHandle, impulse: true, impulse, point);

    /// <summary>The layers this object is on, as bits.</summary>
    public uint GetLayers(GameObject body) => (uint)Read(body, BodySetting.Layers);

    /// <summary>Puts this object on <paramref name="layers"/>, as bits; see <see cref="PhysicsLayers"/>.</summary>
    [SagaBlock("put on layers {layers}", Category = "Physics", Level = BlockLevel.Low,
        Description = "Layer bits: 1 is layer 0, 2 is layer 1, 4 is layer 2 and so on.")]
    public bool SetLayers(uint layers) => SetLayers(Self, layers);

    public bool SetLayers(GameObject body, uint layers) => Write(body, BodySetting.Layers, layers);

    /// <summary>The layers this object collides with, as bits.</summary>
    public uint GetCollidesWith(GameObject body) => (uint)Read(body, BodySetting.CollidesWith);

    /// <summary>Makes this object collide only with bodies on <paramref name="layers"/>.</summary>
    [SagaBlock("collide only with layers {layers}", Category = "Physics", Level = BlockLevel.Low,
        Description = "Bodies on other layers pass through this one.")]
    public bool SetCollidesWith(uint layers) => SetCollidesWith(Self, layers);

    public bool SetCollidesWith(GameObject body, uint layers) => Write(body, BodySetting.CollidesWith, layers);

    /// <summary>Lets this object rest: it stops moving and costs nothing until something wakes it.</summary>
    [SagaBlock("{~}", Category = "Physics", Level = BlockLevel.Low, Family = "sleep", Choice = "go to sleep",
        Description = "A sleeping body costs nothing until it is hit or pushed.")]
    public bool Sleep() => Sleep(Self);

    public bool Sleep(GameObject body) => Write(body, BodySetting.Asleep, 1.0);

    /// <summary>Wakes this object so it moves and falls again.</summary>
    [SagaBlock("{~}", Category = "Physics", Level = BlockLevel.Low, Family = "sleep", Choice = "wake up",
        Description = "Wakes a sleeping body.")]
    public bool Wake() => Wake(Self);

    public bool Wake(GameObject body) => Write(body, BodySetting.Asleep, 0.0);

    /// <summary>True when the body is resting.</summary>
    public bool IsAsleep(GameObject body) => Read(body, BodySetting.Asleep) != 0.0;

    /// <summary>How strongly gravity pulls the body: 1 is normal, 0 floats, 2 falls twice as fast.</summary>
    public float GetGravityScale(GameObject body) => (float)Read(body, BodySetting.GravityScale);

    [SagaBlock("set gravity scale to {scale}", Category = "Physics", Level = BlockLevel.Low,
        Description = "1 is normal gravity, 0 floats, 2 falls twice as fast.")]
    public bool SetGravityScale(float scale) => SetGravityScale(Self, scale);

    public bool SetGravityScale(GameObject body, float scale) => Write(body, BodySetting.GravityScale, scale);

    /// <summary>The body's mass in kilograms, 0 for an object without a moving RigidBody.</summary>
    public float GetMass(GameObject body) => (float)Read(body, BodySetting.Mass);

    // ─── Inside ────────────────────────────────────────────────────────────

    private double Read(GameObject body, BodySetting setting)
    {
        ArgumentNullException.ThrowIfNull(body);
        return body.Host is { } host && host.TryGetBodySetting(body.EntityHandle, setting, out var value) ? value : 0.0;
    }

    private bool Write(GameObject body, BodySetting setting, double value) =>
        Writable(body) && body.Host!.TrySetBodySetting(body.EntityHandle, setting, value);

    private static bool Writable(GameObject body)
    {
        ArgumentNullException.ThrowIfNull(body);
        return body.Host is not null && ScriptPhysics.OwnedHere(body);
    }

    private int Apply(BodyList bodies, PhysicsBatchKind kind, Vector3 value)
    {
        ArgumentNullException.ThrowIfNull(bodies);
        var host = Host;
        if (host is null || bodies.Count == 0) return 0;
        ReadOnlySpan<Vector3> one = [value];
        var handles = Owned(bodies.Handles, default, out _);
        return Math.Max(0, host.PhysicsApply(handles, kind, one, uniform: true));
    }

    private int Apply(BodyList bodies, PhysicsBatchKind kind, ReadOnlySpan<Vector3> values)
    {
        ArgumentNullException.ThrowIfNull(bodies);
        var host = Host;
        var count = Math.Min(bodies.Count, values.Length);
        if (host is null || count == 0) return 0;
        var handles = Owned(bodies.Handles[..count], values[..count], out var kept);
        return Math.Max(0, host.PhysicsApply(handles, kind, kept, uniform: false));
    }

    /// <summary>
    /// The bodies this machine runs, with their values. Offline that is every
    /// body, so the list is used as it is and nothing is copied.
    /// </summary>
    private ReadOnlySpan<long> Owned(ReadOnlySpan<long> handles, ReadOnlySpan<Vector3> values,
        out ReadOnlySpan<Vector3> keptValues)
    {
        keptValues = values;
        if (NetHub.Instance.Role == NetRole.Offline) return handles;
        if (owned.Length < handles.Length)
        {
            owned = new long[Math.Max(handles.Length, owned.Length * 2)];
            ownedValues = new Vector3[owned.Length];
        }
        var kept = 0;
        for (var index = 0; index < handles.Length; ++index)
        {
            if (!ScriptPhysics.OwnedHere(handles[index])) continue;
            owned[kept] = handles[index];
            if (!values.IsEmpty) ownedValues[kept] = values[index];
            ++kept;
        }
        keptValues = values.IsEmpty ? values : ownedValues.AsSpan(0, kept);
        return owned.AsSpan(0, kept);
    }
}
