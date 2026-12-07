// SPDX-License-Identifier: MPL-2.0
// Low-level access for systems: work on every object that shares a behavior in
// one engine call instead of one call per object. Buffers are reused, so a
// query that does not grow allocates nothing.
using System.Text;

namespace SagaEngine.Scripting;

/// <summary>
/// The objects that have one behavior attached, from <c>World.Query&lt;T&gt;()</c>.
/// Objects keep the order they were created in, so a game runs the same way
/// every time.
/// </summary>
public sealed class EntityQuery
{
    private const int InitialCapacity = 16;

    private readonly NativeScriptHost? host;
    private readonly byte[] behaviorClassUtf8;
    private long[] entities = new long[InitialCapacity];
    private Vector3[] positions = new Vector3[InitialCapacity];

    internal EntityQuery(NativeScriptHost? host, Type behavior)
    {
        this.host = host;
        behaviorClassUtf8 = Encoding.UTF8.GetBytes((behavior.FullName ?? behavior.Name) + "\0");
    }

    /// <summary>How many objects the query found.</summary>
    public int Count { get; private set; }

    /// <summary>
    /// The positions of all found objects, read in one call. The span stays valid
    /// until the next call on this query; change it and pass it to
    /// <see cref="SetPositions"/> to move the objects.
    /// </summary>
    public Span<Vector3> Positions()
    {
        if (positions.Length < Count) positions = new Vector3[entities.Length];
        var span = positions.AsSpan(0, Count);
        if (Count > 0 && host?.TryGetEntityPositions(entities.AsSpan(0, Count), span) != true)
            span.Clear();
        return span;
    }

    /// <summary>Moves the found objects to <paramref name="values"/>, in the same order, in one call.</summary>
    public void SetPositions(ReadOnlySpan<Vector3> values)
    {
        var count = Math.Min(values.Length, Count);
        if (count > 0) host?.TrySetEntityPositions(entities.AsSpan(0, count), values[..count]);
    }

    internal void Refresh()
    {
        if (host is null)
        {
            Count = 0;
            return;
        }

        var total = host.QueryBehaviorEntities(behaviorClassUtf8, entities);
        if (total > entities.Length)
        {
            entities = new long[Math.Max(total, entities.Length * 2)];
            total = host.QueryBehaviorEntities(behaviorClassUtf8, entities);
        }

        Count = Math.Clamp(total, 0, entities.Length);
    }
}
