// SPDX-License-Identifier: MIT

using System;

namespace ArenaRush;

/// <summary>The deterministic lifecycle of one timed Arena Rush round.</summary>
public enum ArenaRushRoundPhase
{
    PreStart = 0,
    Armed = 1,
    Running = 2,
    Suspended = 3,
    Won = 4,
    Timeout = 5,
}

/// <summary>Authored values used to create or restart a round.</summary>
public readonly record struct ArenaRushRoundRules(double DurationSeconds, int TargetProgress);

/// <summary>Value-only round state. No engine clock or service is captured.</summary>
public readonly record struct ArenaRushRoundState(
    ArenaRushRoundRules Rules,
    ArenaRushRoundPhase Phase,
    int Progress,
    double RemainingSeconds);

/// <summary>Pure, deterministic round transitions owned by the sample.</summary>
public static class ArenaRushRound
{
    public static ArenaRushRoundState Create(ArenaRushRoundRules rules)
    {
        if (!double.IsFinite(rules.DurationSeconds) || rules.DurationSeconds <= 0)
            throw new ArgumentOutOfRangeException(nameof(rules), "Duration must be finite and positive.");
        if (rules.TargetProgress <= 0)
            throw new ArgumentOutOfRangeException(nameof(rules), "Target progress must be positive.");
        return new ArenaRushRoundState(rules, ArenaRushRoundPhase.PreStart, 0, rules.DurationSeconds);
    }

    public static ArenaRushRoundState Restart(ArenaRushRoundState state) => Create(state.Rules);

    public static ArenaRushRoundState Arm(ArenaRushRoundState state) =>
        state.Phase == ArenaRushRoundPhase.PreStart
            ? state with { Phase = ArenaRushRoundPhase.Armed }
            : state;

    public static ArenaRushRoundState StartOnce(ArenaRushRoundState state) =>
        state.Phase == ArenaRushRoundPhase.Armed
            ? state with { Phase = ArenaRushRoundPhase.Running }
            : state;

    public static ArenaRushRoundState Suspend(ArenaRushRoundState state) =>
        state.Phase == ArenaRushRoundPhase.Running
            ? state with { Phase = ArenaRushRoundPhase.Suspended }
            : state;

    public static ArenaRushRoundState Resume(ArenaRushRoundState state) =>
        state.Phase == ArenaRushRoundPhase.Suspended
            ? state with { Phase = ArenaRushRoundPhase.Running }
            : state;

    public static ArenaRushRoundState AddProgress(ArenaRushRoundState state, int amount)
    {
        if (state.Phase != ArenaRushRoundPhase.Running || amount <= 0) return state;
        var progress = (int)Math.Min(state.Rules.TargetProgress, (long)state.Progress + amount);
        return state with
        {
            Progress = progress,
            Phase = progress >= state.Rules.TargetProgress
                ? ArenaRushRoundPhase.Won
                : ArenaRushRoundPhase.Running,
        };
    }

    /// <summary>Advances the round clock while it is running.</summary>
    public static ArenaRushRoundState AdvanceTime(ArenaRushRoundState state, double deltaSeconds)
    {
        if (!double.IsFinite(deltaSeconds) || deltaSeconds < 0)
            throw new ArgumentOutOfRangeException(
                nameof(deltaSeconds), "Delta time must be finite and non-negative.");
        if (state.Phase != ArenaRushRoundPhase.Running || deltaSeconds == 0) return state;
        var remaining = Math.Max(0, state.RemainingSeconds - deltaSeconds);
        return remaining == 0
            ? state with { Phase = ArenaRushRoundPhase.Timeout, RemainingSeconds = 0 }
            : state with { RemainingSeconds = remaining };
    }
}

/// <summary>Whether an energy core can be collected or is waiting to respawn.</summary>
public enum EnergyCorePhase
{
    Active = 0,
    Respawning = 1,
}

/// <summary>Authored values for one energy core.</summary>
public readonly record struct EnergyCoreRules(
    double RespawnDelaySeconds,
    int SpawnCount,
    int InitialSpawnIndex = 0);

/// <summary>Value-only energy core state with no entity, pool, or clock ownership.</summary>
public readonly record struct EnergyCoreSlot(
    EnergyCoreRules Rules,
    EnergyCorePhase Phase,
    int SpawnIndex,
    double RespawnRemainingSeconds);

/// <summary>Pure, deterministic energy core transitions owned by the sample.</summary>
public static class EnergyCoreLifecycle
{
    public static EnergyCoreSlot Create(EnergyCoreRules rules)
    {
        if (!double.IsFinite(rules.RespawnDelaySeconds) || rules.RespawnDelaySeconds < 0)
            throw new ArgumentOutOfRangeException(
                nameof(rules), "Respawn delay must be finite and non-negative.");
        if (rules.SpawnCount <= 0)
            throw new ArgumentOutOfRangeException(nameof(rules), "Spawn count must be positive.");
        var normalized = rules with
        {
            InitialSpawnIndex = SelectSpawnIndex(rules.InitialSpawnIndex, rules.SpawnCount),
        };
        return new EnergyCoreSlot(normalized, EnergyCorePhase.Active, normalized.InitialSpawnIndex, 0);
    }

    public static EnergyCoreSlot Reset(EnergyCoreSlot slot) => Create(slot.Rules);

    /// <summary>Collects an active core and starts its respawn delay.</summary>
    public static EnergyCoreSlot Collect(EnergyCoreSlot slot) =>
        slot.Phase == EnergyCorePhase.Active
            ? slot with
            {
                Phase = EnergyCorePhase.Respawning,
                RespawnRemainingSeconds = slot.Rules.RespawnDelaySeconds,
            }
            : slot;

    /// <summary>
    /// Advances a pending respawn. When the delay has elapsed the core becomes
    /// active again at the spawn point chosen by <paramref name="selectionOrdinal"/>.
    /// </summary>
    public static EnergyCoreSlot Advance(
        EnergyCoreSlot slot, double deltaSeconds, int selectionOrdinal, out bool respawned)
    {
        if (!double.IsFinite(deltaSeconds) || deltaSeconds < 0)
            throw new ArgumentOutOfRangeException(
                nameof(deltaSeconds), "Delta time must be finite and non-negative.");
        respawned = false;
        if (slot.Phase != EnergyCorePhase.Respawning) return slot;
        var remaining = Math.Max(0, slot.RespawnRemainingSeconds - deltaSeconds);
        if (remaining > 0) return slot with { RespawnRemainingSeconds = remaining };
        respawned = true;
        return slot with
        {
            Phase = EnergyCorePhase.Active,
            SpawnIndex = SelectSpawnIndex(selectionOrdinal, slot.Rules.SpawnCount),
            RespawnRemainingSeconds = 0,
        };
    }

    public static int SelectSpawnIndex(int selectionOrdinal, int spawnCount)
    {
        if (spawnCount <= 0) throw new ArgumentOutOfRangeException(nameof(spawnCount));
        var remainder = selectionOrdinal % spawnCount;
        return remainder < 0 ? remainder + spawnCount : remainder;
    }
}
