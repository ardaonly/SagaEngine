// SPDX-License-Identifier: MIT

using SagaEngine.Scripting;

namespace ArenaRush;

/// <summary>Sample-owned composition around the energy core value lifecycle.</summary>
public sealed class EnergyCoreController : SagaBehavior
{
    public readonly record struct EnergyCoreState(EnergyCoreSlot Value);

    public static EnergyCoreState Create(double respawnDelaySeconds, int spawnCount, int index) =>
        new(EnergyCoreLifecycle.Create(
            new EnergyCoreRules(respawnDelaySeconds, spawnCount, index)));

    public static EnergyCoreState Reset(EnergyCoreState state) =>
        new(EnergyCoreLifecycle.Reset(state.Value));

    public static EnergyCoreState Collect(EnergyCoreState state) =>
        new(EnergyCoreLifecycle.Collect(state.Value));

    public static (EnergyCoreState State, bool Completed) Advance(
        EnergyCoreState state, double deltaSeconds, int selectionOrdinal)
    {
        var next = EnergyCoreLifecycle.Advance(
            state.Value, deltaSeconds, selectionOrdinal, out var respawned);
        return (new EnergyCoreState(next), respawned);
    }
}
