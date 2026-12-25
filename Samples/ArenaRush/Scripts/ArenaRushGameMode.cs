// SPDX-License-Identifier: MIT

using SagaEngine.Scripting;

namespace ArenaRush;

/// <summary>Compiled owner of all Arena Rush rules; native code supplies primitives only.</summary>
[SagaBehaviorModule("behavior://arena-rush/game-mode")]
public sealed class ArenaRushGameMode : SagaBehavior
{
    private const float PlayerSpeed = 6.0F;
    private const int EnergyCoreScore = 10;
    private const double EnergyCoreRespawnSeconds = 2.0;
    private static readonly string[] CoreIds =
        ["core-01", "core-02", "core-03", "core-04", "core-05"];
    private static readonly string[] SpawnIds =
        ["spawn-01", "spawn-02", "spawn-03", "spawn-04", "spawn-05"];

    private ArenaRushRoundState challenge;
    private int coreScore;
    private int activeCollectibleCount;
    private ArenaRushCollectibleStore cores = null!;
    private GameObject player = null!;
    private GameObject door = null!;
    private GameObject[] coreEntities = [];
    private GameObject[] spawnEntities = [];
    private Vector3 initialPlayerPosition;
    private int spawnOrdinal;
    private bool initialized;

    public override void OnStart()
    {
        if (!Context.Configuration.TryGetDouble(
                "challengeDurationSeconds", out var duration) ||
            !Context.Configuration.TryGetInt32("targetProgress", out var target) ||
            !Context.Configuration.TryGetInt32(
                "activeCollectibleCount", out var authoredActiveCount))
            throw new InvalidOperationException(
                "Arena Rush authored instance configuration is incomplete.");
        Initialize(duration, target, EnergyCoreScore, authoredActiveCount,
            EnergyCoreRespawnSeconds);

        player = RequiredEntity("player");
        door = RequiredEntity("arena-door");
        coreEntities =
        [
            RequiredEntity("core-01"),
            RequiredEntity("core-02"),
            RequiredEntity("core-03"),
            RequiredEntity("core-04"),
            RequiredEntity("core-05"),
        ];
        spawnEntities =
        [
            RequiredEntity("spawn-01"),
            RequiredEntity("spawn-02"),
            RequiredEntity("spawn-03"),
            RequiredEntity("spawn-04"),
            RequiredEntity("spawn-05"),
        ];
        initialPlayerPosition = player.TryGetPosition(out var position)
            ? new Vector3(position.X, position.Y, position.Z)
            : default;
        ResetWorld();
        Publish();
    }

    public override void OnUpdate(float deltaTime)
    {
        if (!initialized || !float.IsFinite(deltaTime) || deltaTime < 0) return;

        if (challenge.Phase == ArenaRushRoundPhase.Running)
        {
            MovePlayer(deltaTime);
            challenge = ArenaRushRound.AdvanceTime(challenge, deltaTime);
            if (challenge.Phase == ArenaRushRoundPhase.Timeout) Context.Input.PushContext("Results");
            AdvanceRespawns(deltaTime);
        }
        Publish();
    }

    [SagaAction("StartChallenge")]
    public void StartChallenge()
    {
        if (!initialized || challenge.Phase != ArenaRushRoundPhase.PreStart) return;
        challenge = ArenaRushRound.Arm(challenge);
        Context.Input.PopContext("Menu");
        if (challenge.Phase == ArenaRushRoundPhase.Armed && door is not null)
            door.TrySetActive(false);
        Publish();
    }

    [SagaAction("EnterChallengeStartVolume")]
    public void EnterChallengeStartVolume()
    {
        if (!initialized) return;
        challenge = ArenaRushRound.StartOnce(challenge);
        Publish();
    }

    [SagaAction("FocusLost")]
    public void FocusLost()
    {
        if (!initialized || challenge.Phase == ArenaRushRoundPhase.Suspended) return;
        challenge = ArenaRushRound.Suspend(challenge);
        if (challenge.Phase == ArenaRushRoundPhase.Suspended) Context.Input.PushContext("Pause");
        Publish();
    }

    [SagaAction("Resume")]
    public void Resume()
    {
        if (!initialized || challenge.Phase != ArenaRushRoundPhase.Suspended) return;
        challenge = ArenaRushRound.Resume(challenge);
        Context.Input.PopContext("Pause");
        Publish();
    }

    [SagaAction("Restart")]
    public void Restart()
    {
        if (!initialized) return;
        challenge = ArenaRushRound.Restart(challenge);
        Context.Input.PopContext("Results");
        Context.Input.PushContext("Menu");
        Context.Input.PopContext("Pause");
        spawnOrdinal = 0;
        cores.Reset();
        ResetWorld();
        Publish();
    }

    [SagaAction("Exit")]
    public void Exit() => Context.Runtime.RequestExit();

    [SagaAction("CollectCore01")]
    public void CollectCore01() => CollectCore(0);
    [SagaAction("CollectCore02")]
    public void CollectCore02() => CollectCore(1);
    [SagaAction("CollectCore03")]
    public void CollectCore03() => CollectCore(2);
    [SagaAction("CollectCore04")]
    public void CollectCore04() => CollectCore(3);
    [SagaAction("CollectCore05")]
    public void CollectCore05() => CollectCore(4);

    internal void InitializeForTests(
        double duration, int target, int value, int activeCount, double respawn) =>
        Initialize(duration, target, value, activeCount, respawn);

    private void Initialize(
        double duration, int target, int value, int activeCount, double respawn)
    {
        if (value <= 0) throw new ArgumentOutOfRangeException(nameof(value));
        if (activeCount is < 1 or > 5)
            throw new ArgumentOutOfRangeException(nameof(activeCount));
        challenge = ArenaRushRound.Create(new ArenaRushRoundRules(duration, target));
        coreScore = value;
        activeCollectibleCount = activeCount;
        cores = new ArenaRushCollectibleStore(CoreIds.Length, respawn, SpawnIds.Length);
        initialized = true;
    }

    private void CollectCore(int index)
    {
        if (!initialized || challenge.Phase != ArenaRushRoundPhase.Running ||
            index < 0 || index >= cores.Count || !cores.TryCollect(index)) return;
        if (index < coreEntities.Length) coreEntities[index].TrySetActive(false);
        challenge = ArenaRushRound.AddProgress(challenge, coreScore);
        if (challenge.Phase == ArenaRushRoundPhase.Won) Context.Input.PushContext("Results");
        Publish();
    }

    private void AdvanceRespawns(double deltaSeconds)
    {
        cores.AdvanceAll(deltaSeconds, spawnOrdinal);
        for (var index = 0; index < cores.Count; ++index)
        {
            if (!cores.CompletedRespawn(index)) continue;
            ++spawnOrdinal;
            var spawnIndex = cores.SpawnIndex(index);
            if (index < coreEntities.Length && spawnIndex < spawnEntities.Length &&
                spawnEntities[spawnIndex].TryGetPosition(out var spawn))
            {
                coreEntities[index].TrySetPosition(spawn.X, spawn.Y, spawn.Z);
                coreEntities[index].TrySetActive(true);
            }
        }
    }

    private void MovePlayer(float deltaTime)
    {
        if (player is null || !player.TryGetPosition(out var position)) return;
        var move = Context.Input.Vector("Move");
        var speed = Context.Input.IsHeld("Sprint") ? PlayerSpeed * 1.5F : PlayerSpeed;
        var distance = speed * deltaTime + (Context.Input.IsPressed("Dash") ? 1.25F : 0F);
        player.TrySetPosition(
            Math.Clamp(position.X + move.X * distance, -9.0F, 9.0F),
            position.Y,
            Math.Clamp(position.Z + move.Y * distance, -9.0F, 9.0F));
    }

    private void ResetWorld()
    {
        if (door is not null) door.TrySetActive(true);
        if (player is not null)
        {
            player.TrySetPosition(
                initialPlayerPosition.X, initialPlayerPosition.Y, initialPlayerPosition.Z);
            player.TrySetActive(false);
        }
        for (var index = 0; index < coreEntities.Length; ++index)
            coreEntities[index].TrySetActive(index < activeCollectibleCount);
    }

    private void Publish()
    {
        if (!initialized) return;
        Screen.Text("challenge.phase", challenge.Phase.ToString());
        Screen.Number("challenge.score", challenge.Progress);
        Screen.Bar("challenge.energy", Math.Clamp(
            (double)challenge.Progress / challenge.Rules.TargetProgress, 0.0, 1.0));
        Screen.Number("challenge.target", challenge.Rules.TargetProgress);
        Screen.Number("challenge.remaining-seconds", challenge.RemainingSeconds);
        Screen.Text("challenge.result-title", challenge.Phase switch
        {
            ArenaRushRoundPhase.Won => "Arena Cleared",
            ArenaRushRoundPhase.Timeout => "Time Expired",
            _ => string.Empty,
        });
        Context.State.TrySetBool(
            "challenge.player-enabled",
            challenge.Phase is ArenaRushRoundPhase.Armed or ArenaRushRoundPhase.Running);
        Context.State.TrySetBool(
            "challenge.door-open", challenge.Phase is ArenaRushRoundPhase.Armed or ArenaRushRoundPhase.Running);
        Screen.Number("challenge.active-cores", cores.ActiveCount);
        Screen.Number(
            "challenge.pending-respawns", cores.PendingRespawnCount);
        if (player is not null)
            player.TrySetActive(
                challenge.Phase is ArenaRushRoundPhase.Armed or ArenaRushRoundPhase.Running);
    }

    private GameObject RequiredEntity(string stableId)
    {
        if (stableId == "player" &&
            Context.World.TryFindEntity("player", out var playerEntity))
            return playerEntity;
        if (stableId == "arena-door" &&
            Context.World.TryFindEntity("arena-door", out var doorEntity))
            return doorEntity;
        if (stableId == "core-01" &&
            Context.World.TryFindEntity("core-01", out var core01)) return core01;
        if (stableId == "core-02" &&
            Context.World.TryFindEntity("core-02", out var core02)) return core02;
        if (stableId == "core-03" &&
            Context.World.TryFindEntity("core-03", out var core03)) return core03;
        if (stableId == "core-04" &&
            Context.World.TryFindEntity("core-04", out var core04)) return core04;
        if (stableId == "core-05" &&
            Context.World.TryFindEntity("core-05", out var core05)) return core05;
        if (stableId == "spawn-01" &&
            Context.World.TryFindEntity("spawn-01", out var spawn01)) return spawn01;
        if (stableId == "spawn-02" &&
            Context.World.TryFindEntity("spawn-02", out var spawn02)) return spawn02;
        if (stableId == "spawn-03" &&
            Context.World.TryFindEntity("spawn-03", out var spawn03)) return spawn03;
        if (stableId == "spawn-04" &&
            Context.World.TryFindEntity("spawn-04", out var spawn04)) return spawn04;
        if (stableId == "spawn-05" &&
            Context.World.TryFindEntity("spawn-05", out var spawn05)) return spawn05;
        throw new InvalidOperationException($"Missing runtime entity: {stableId}");
    }
}
