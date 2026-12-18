// SPDX-License-Identifier: MPL-2.0
/// @file LowLevel.cs
/// @brief Typed selection of live script objects and batch transform access.

using System.Text;

namespace SagaEngine.Scripting;

public interface IQueryTerm { }
public interface IScriptComponent : IQueryTerm { }

// these are just filters the actual components stay in the world
public readonly struct TransformComponent : IScriptComponent { }
public readonly struct EntityStateComponent : IScriptComponent { }
public readonly struct TintComponent : IScriptComponent { }
public readonly struct DirectionalLightComponent : IScriptComponent { }
public readonly struct LocalLightComponent : IScriptComponent { }

internal static class ComponentFilter
{
    // Matches ScriptComponentMask in ISagaScriptHost.hpp.
    internal static int Mask(Type type)
    {
        if (type == typeof(TransformComponent)) return 1;
        if (type == typeof(EntityStateComponent)) return 2;
        if (type == typeof(TintComponent)) return 4;
        if (type == typeof(DirectionalLightComponent)) return 8;
        if (type == typeof(LocalLightComponent)) return 16;
        throw new NotSupportedException($"Unsupported ECS query term {type.Name}");
    }
}

// Matches QueryEntitiesFromManaged in the native host.
[Flags]
internal enum HierarchyQueryFlags
{
    None = 0,
    IncludeSelf = 1,
    Parents = 2
}

/// <summary>Live matches refreshed by world and hierarchy queries. Position buffers are reused.</summary>
public sealed class EntityQuery
{
    private const int InitialCapacity = 16;

    private readonly NativeScriptHost? host;
    private readonly byte[]? behaviorClassUtf8;
    private readonly int mask;
    private long[] entities = new long[InitialCapacity];
    private Vector3[] positions = new Vector3[InitialCapacity];

    internal EntityQuery(NativeScriptHost? host, Type first, Type? second)
    {
        this.host = host;
        if (typeof(SagaScript).IsAssignableFrom(first))
            behaviorClassUtf8 = Encoding.UTF8.GetBytes((first.FullName ?? first.Name) + "\0");
        else
            mask = ComponentFilter.Mask(first);
        if (second is not null) mask |= ComponentFilter.Mask(second);
    }

    /// <summary>Returns a handle to the same object used by Self and World.Find.</summary>
    public GameObject this[int index] => (uint)index < (uint)Count
        ? new GameObject(host, entities[index])
        : throw new ArgumentOutOfRangeException(nameof(index));

    /// <summary>How many objects the query found.</summary>
    public int Count { get; private set; }

    /// <summary>
    /// The local positions of all found objects, read in one call. The span stays valid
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

    /// <summary>The found objects' handles, for calls that take many objects at once.</summary>
    internal ReadOnlySpan<long> Handles => entities.AsSpan(0, Count);

    internal NativeScriptHost? Host => host;

    internal GameObject FirstOrInvalid => Count > 0 ? this[0] : GameObject.Invalid;

    internal void Refresh(long? root = null, HierarchyQueryFlags flags = HierarchyQueryFlags.None)
    {
        if (host is null || root is <= 0)
        {
            Count = 0;
            return;
        }

        var total = host.QueryEntities(behaviorClassUtf8, mask, root ?? 0, flags, entities);
        if (total > entities.Length)
        {
            entities = new long[Math.Max(total, entities.Length * 2)];
            total = host.QueryEntities(behaviorClassUtf8, mask, root ?? 0, flags, entities);
        }

        Count = Math.Clamp(total, 0, entities.Length);
    }
}
