// SPDX-License-Identifier: MPL-2.0
namespace SagaEngine.Scripting;

/// <summary>Tests a character's offset from this hazard in world meters.</summary>
public interface IPlayerHazard
{
    bool HitsPlayer(Vector3 offset);
}

// The server keeps contact history with the actual character. A replacement
// character starts at its own spawn and a reconnect gets a fresh Player.
internal sealed class PlayerRun(long character, Vector3 start)
{
    internal readonly long Character = character;
    internal readonly Vector3 Start = start;
    internal long Checkpoint;
    internal long LastReturn = -1;
    internal readonly HashSet<long> Contacts = new();
    internal readonly HashSet<SagaScript> Shields = new();
}

public abstract partial class SagaScript
{
    /// <summary>Spend one key from the nearest eligible player. A chest can reward the same player.</summary>
    protected bool TryUsePlayerKey(float distance, out bool nearby, int coins = 0)
    {
        var holder = NearestPlayer(distance, true, out nearby, out var tied);
        if (holder is null || !Shared.TrySpendKey(holder.Id, !Game.IsMultiplayer, coins)) return false;
        if (tied) Session.LastTiedCollector = holder.Id;
        return true;
    }

    /// <summary>Find a live character in range, using this behavior's own transform permissions.</summary>
    protected GameObject? NearestCharacter(float distance)
    {
        var player = NearestPlayer(distance, false, out _, out _);
        return player is not null && Context.Host is { } host &&
               TryPlayerPosition(host, player, out _, out var handle) ? new GameObject(host, handle) : null;
    }

    private PlayerRun? GetRun(NativeScriptHost host, Player player, out Vector3 world)
    {
        if (!TryPlayerPosition(host, player, out world, out var handle)) return null;
        if (player.Run is { } run && run.Character == handle) return run;
        if (!host.TryGetPosition(handle, out var local)) return null;
        var start = new Vector3(local.X, local.Y, local.Z);
        if (player.Run is not null)
        {
            Shared.SetForPlayer("checkpoint.set", player.Id, 0);
            Shared.SetForPlayer("shield", player.Id, 0);
        }
        player.Run = new PlayerRun(handle, start);
        if (!Game.IsMultiplayer && !Shared.AtLeast("start.set", 1))
        {
            Shared.Set("start.x", start.X);
            Shared.Set("start.y", start.Y);
            Shared.Set("start.z", start.Z);
            Shared.Set("start.set", 1);
        }
        return player.Run;
    }

    /// <summary>Set up individual attempts in multiplayer. Solo scenes keep their usual game-over rules.</summary>
    protected bool StartPlayerLives(int count)
    {
        if (!Game.IsMultiplayer) return false;
        if (!Game.IsServer || Session.LivesPerRun > 0) return true;
        Session.LivesPerRun = Math.Max(1, count);
        foreach (var player in Game.Players) Shared.TryAward("lives", player.Id, Session.LivesPerRun);
        return true;
    }

    private Player? shieldRecipient;

    /// <summary>Protect only the player who picked up this shield.</summary>
    protected bool TryShieldNearestPlayer(float distance)
    {
        if (shieldRecipient is not null || Context.Host is not { } host) return false;
        var holder = NearestPlayer(distance, false, out _, out var tied);
        if (holder is null || GetRun(host, holder, out _) is not { } run) return false;
        if (tied) Session.LastTiedCollector = holder.Id;
        shieldRecipient = holder;
        run.Shields.Add(this);
        Shared.SetForPlayer("shield", holder.Id, 1);
        if (!Game.IsMultiplayer) Shared.Set("shield", 1);
        return true;
    }

    /// <summary>Expire this shield without cancelling a second one.</summary>
    protected internal void ReleaseShield()
    {
        var player = shieldRecipient;
        shieldRecipient = null;
        if (player?.Run is not { } run || !run.Shields.Remove(this) || run.Shields.Count != 0) return;
        Shared.SetForPlayer("shield", player.Id, 0);
        if (!Game.IsMultiplayer) Shared.Set("shield", 0);
    }

    /// <summary>Remember each arrival. Green means at least one player still uses this post.</summary>
    protected bool UpdatePlayerCheckpoint(float distance)
    {
        if (!Game.IsServer || !float.IsFinite(distance) || distance < 0 || Context.Host is not { } host ||
            !host.TryGetWorldPosition(Self.EntityHandle, out var center)) return false;
        var active = false;
        var players = Game.Players;
        for (var i = 0; i < players.Count; ++i)
        {
            var player = players[i];
            var run = GetRun(host, player, out var world);
            if (run is null) continue;
            var id = Self.EntityHandle;
            if (Vector3.Distance(world, center) <= distance)
            {
                if (!run.Contacts.Contains(id) && host.TryGetPosition(run.Character, out var local))
                {
                    run.Contacts.Add(id);
                    run.Checkpoint = id;
                    // Save in the same local coordinates that TrySetPosition expects.
                    Shared.SetForPlayer("checkpoint.x", player.Id, local.X);
                    Shared.SetForPlayer("checkpoint.y", player.Id, local.Y);
                    Shared.SetForPlayer("checkpoint.z", player.Id, local.Z);
                    Shared.SetForPlayer("checkpoint.set", player.Id, 1);
                    if (!Game.IsMultiplayer)
                    {
                        Shared.Set("checkpoint.x", local.X);
                        Shared.Set("checkpoint.y", local.Y);
                        Shared.Set("checkpoint.z", local.Z);
                        Shared.Set("checkpoint.set", 1);
                    }
                    Log.Info($"{player.Name}: checkpoint!");
                }
            }
            else run.Contacts.Remove(id);
            active |= run.Checkpoint == id;
        }
        return active;
    }

    /// <summary>Where this locally controlled character returns after falling out of the scene.</summary>
    protected Vector3 LastCheckpointOrStart(Vector3 start) =>
        Game.LocalPlayer is { } player ? PlayerReturnPoint(player, start) : start;

    private Vector3 PlayerReturnPoint(Player player, Vector3 start)
    {
        if (Game.IsMultiplayer)
        {
            if (Shared.GetForPlayer("checkpoint.set", player.Id) == 0) return start;
            return new Vector3(Shared.GetForPlayer("checkpoint.x", player.Id),
                Shared.GetForPlayer("checkpoint.y", player.Id), Shared.GetForPlayer("checkpoint.z", player.Id));
        }
        if (Shared.AtLeast("checkpoint.set", 1))
            return new Vector3(Shared.Get("checkpoint.x"), Shared.Get("checkpoint.y"), Shared.Get("checkpoint.z"));
        if (Shared.AtLeast("start.set", 1))
            return new Vector3(Shared.Get("start.x"), Shared.Get("start.y"), Shared.Get("start.z"));
        return start;
    }

    /// <summary>
    /// Ends the round: the game was won or lost. Hazards and enemies leave the
    /// players alone until the scene starts again or another scene begins.
    /// </summary>
    protected void EndRound() => Session.RoundOver = true;

    /// <summary>Whether the round was won or lost and the game waits to start again.</summary>
    protected bool IsRoundOver => Session.RoundOver;

    /// <summary>Send each player entering this hazard to their own most recent safe point.</summary>
    protected int RespawnPlayersInZone(bool ignoreShield = false)
    {
        if (!Game.IsServer || Session.RoundOver || this is not IPlayerHazard hazard || Context.Host is not { } host ||
            !host.TryGetWorldPosition(Self.EntityHandle, out var center)) return 0;
        var count = 0;
        var players = Game.Players;
        for (var i = 0; i < players.Count; ++i)
        {
            var player = players[i];
            var run = GetRun(host, player, out var world);
            if (run is null) continue;
            if (!hazard.HitsPlayer(world - center))
            {
                run.Contacts.Remove(Self.EntityHandle);
                continue;
            }
            if (run.LastReturn == NetHub.Instance.Tick || run.Contacts.Contains(Self.EntityHandle)) continue;
            if (!ignoreShield && (run.Shields.Count > 0 || (!Game.IsMultiplayer && Shared.AtLeast("shield", 1))))
                continue;
            var lives = Session.LivesPerRun;
            var restart = lives > 0 && Shared.GetForPlayer("lives", player.Id) <= 1;
            var point = restart ? run.Start : PlayerReturnPoint(player, run.Start);
            if (!host.TrySetPosition(run.Character, point.X, point.Y, point.Z)) continue;
            if (lives > 0)
            {
                // The last attempt starts a new run for just this player.
                var remaining = Shared.GetForPlayer("lives", player.Id);
                Shared.TryAward("lives", player.Id, restart ? lives - remaining : -1);
                if (restart)
                {
                    run.Checkpoint = 0;
                    run.Contacts.Clear();
                    Shared.SetForPlayer("checkpoint.set", player.Id, 0);
                    Log.Info($"{player.Name} is starting again.");
                }
            }
            if (ignoreShield)
            {
                run.Shields.Clear();
                Shared.SetForPlayer("shield", player.Id, 0);
                if (!Game.IsMultiplayer) Shared.Set("shield", 0);
            }
            run.LastReturn = NetHub.Instance.Tick;
            run.Contacts.Add(Self.EntityHandle);
            Shared.TryAward("falls", player.Id, 1);
            ++count;
        }
        return count;
    }
}
