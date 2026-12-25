// SPDX-License-Identifier: MIT

using System;
using System.Linq;

namespace ArenaRush;

/// <summary>Owns the lifecycle of every energy core in the arena.</summary>
public sealed class ArenaRushCollectibleStore
{
    private readonly EnergyCoreSlot[] slots;
    private readonly bool[] completed;

    public ArenaRushCollectibleStore(int capacity, double respawnDelaySeconds, int spawnCount)
    {
        if (capacity <= 0) throw new ArgumentOutOfRangeException(nameof(capacity));
        slots = new EnergyCoreSlot[capacity];
        completed = new bool[capacity];
        for (var index = 0; index < slots.Length; ++index)
            slots[index] = EnergyCoreLifecycle.Create(
                new EnergyCoreRules(respawnDelaySeconds, spawnCount, index));
    }

    public int Count => slots.Length;
    public int ActiveCount => slots.Count(slot => slot.Phase == EnergyCorePhase.Active);
    public int PendingRespawnCount => slots.Count(
        slot => slot.Phase == EnergyCorePhase.Respawning);

    public void Reset()
    {
        for (var index = 0; index < slots.Length; ++index)
        {
            slots[index] = EnergyCoreLifecycle.Reset(slots[index]);
            completed[index] = false;
        }
    }

    public bool TryCollect(int index)
    {
        if ((uint)index >= (uint)slots.Length ||
            slots[index].Phase != EnergyCorePhase.Active) return false;
        slots[index] = EnergyCoreLifecycle.Collect(slots[index]);
        return true;
    }

    public int AdvanceAll(double deltaSeconds, int selectionOrdinalBase)
    {
        var completionCount = 0;
        for (var index = 0; index < slots.Length; ++index)
        {
            slots[index] = EnergyCoreLifecycle.Advance(
                slots[index], deltaSeconds, selectionOrdinalBase + completionCount,
                out var respawned);
            completed[index] = respawned;
            if (respawned) ++completionCount;
        }
        return completionCount;
    }

    public bool CompletedRespawn(int index) => completed[index];
    public int SpawnIndex(int index) => slots[index].SpawnIndex;
}
