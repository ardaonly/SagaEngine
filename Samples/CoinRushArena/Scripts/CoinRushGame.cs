// SPDX-License-Identifier: MIT

using System.Collections.Generic;
using SagaEngine.Scripting;

namespace CoinRushArena;

/// <summary>Where a round of Coin Rush stands.</summary>
public enum RoundState
{
    Waiting,
    Countdown,
    Running,
    Finished,
}

/// <summary>
/// The rules of Coin Rush Arena. [Server] keeps them on the server: a player's
/// machine only reports where its runner went, and only this code decides who
/// took a coin, so nobody can hand themselves points. Single player has no
/// server; there this machine runs the same code, so the same game works
/// offline and with up to four players.
/// </summary>
[Server]
public sealed class CoinRushGame : SagaBehavior
{
    public const float RoundSeconds = 60f;
    private const float CountdownSeconds = 3f;
    private const float ResultsSeconds = 8f;
    private const float PickupDistance = 0.9f;
    private const float ArenaHalfSize = 8.5f;
    private const float CoinHeight = 0.6f;

    public static readonly string[] RunnerNames = ["Red", "Blue", "Green", "Yellow"];

    // [Sync] sends these from the server to every player whenever they change.
    [Sync] public RoundState Round;
    [Sync] public float TimeLeft = RoundSeconds;
    [Sync] public int RedCoins;
    [Sync] public int BlueCoins;
    [Sync] public int GreenCoins;
    [Sync] public int YellowCoins;

    private readonly GameObject?[] runners = new GameObject?[4];
    private readonly Vector3[] starts = new Vector3[4];
    private readonly Player?[] seats = new Player?[4];
    private readonly GameObject?[] coins = new GameObject?[6];
    private float roundTimer;
    private bool ready;
    private string? shownRound;
    private string? shownTime;
    private string? shownMessage;
    private string? shownScores;

    public override void OnStart() => Prepare();

    /// <summary>A new player takes the first free runner; a fifth player watches.</summary>
    public override void OnPlayerJoined(Player player)
    {
        Prepare();
        var seat = Array.IndexOf(seats, null);
        if (seat < 0)
        {
            Log.Info($"{player.Name} is watching: all four runners are taken.");
            return;
        }
        var runner = runners[seat];
        if (runner is null) return;
        seats[seat] = player;
        runner.Position = starts[seat];
        runner.Active = true;
        player.Character = runner;
        Log.Info($"{player.Name} plays {RunnerNames[seat]}.");
    }

    /// <summary>The runner of a player who left is put away until someone else joins.</summary>
    public override void OnPlayerLeft(Player player)
    {
        for (var seat = 0; seat < seats.Length; ++seat)
        {
            if (seats[seat]?.Id != player.Id) continue;
            seats[seat] = null;
            runners[seat]?.TrySetActive(false);
        }
        if (Round != RoundState.Finished && PlayerCount() == 0) Round = RoundState.Waiting;
    }

    /// <summary>Starts a round when nobody is playing one; any player may ask.</summary>
    public void StartRound()
    {
        if (Round is RoundState.Countdown or RoundState.Running || PlayerCount() == 0) return;
        RedCoins = BlueCoins = GreenCoins = YellowCoins = 0;
        for (var seat = 0; seat < runners.Length; ++seat)
            if (seats[seat] is not null && runners[seat] is { } runner) runner.Position = starts[seat];
        TimeLeft = RoundSeconds;
        roundTimer = CountdownSeconds;
        Round = RoundState.Countdown;
    }

    /// <summary>The coins of the runner in <paramref name="seat"/> (0 red, 1 blue, 2 green, 3 yellow).</summary>
    public int CoinsOf(int seat) => seat switch
    {
        0 => RedCoins,
        1 => BlueCoins,
        2 => GreenCoins,
        3 => YellowCoins,
        _ => 0,
    };

    public override void OnUpdate(float deltaTime)
    {
        Prepare();
        foreach (var coin in coins) if (coin is { IsValid: true }) coin.Rotate(0f, 120f * deltaTime, 0f);
        switch (Round)
        {
        case RoundState.Countdown:
            roundTimer -= deltaTime;
            if (roundTimer <= 0f) Round = RoundState.Running;
            break;
        case RoundState.Running:
            TimeLeft = MathF.Max(0f, TimeLeft - deltaTime);
            TakeCoins();
            if (TimeLeft <= 0f)
            {
                roundTimer = ResultsSeconds;
                Round = RoundState.Finished;
            }
            break;
        case RoundState.Finished:
            roundTimer -= deltaTime;
            if (roundTimer <= 0f) Round = RoundState.Waiting;
            break;
        }
        KeepRunnersInside();
        Publish();
    }

    private void Prepare()
    {
        if (ready) return;
        ready = true;
        // Scene ids are written out in full so the editor can check them.
        Seat(0, World.Find("runner-red"));
        Seat(1, World.Find("runner-blue"));
        Seat(2, World.Find("runner-green"));
        Seat(3, World.Find("runner-yellow"));
        coins[0] = World.Find("coin-1");
        coins[1] = World.Find("coin-2");
        coins[2] = World.Find("coin-3");
        coins[3] = World.Find("coin-4");
        coins[4] = World.Find("coin-5");
        coins[5] = World.Find("coin-6");
    }

    private void Seat(int seat, GameObject runner)
    {
        if (!runner.IsValid) return;
        runners[seat] = runner;
        starts[seat] = runner.Position;
        runner.TrySetActive(false);
    }

    /// <summary>The server alone decides who reached a coin first.</summary>
    private void TakeCoins()
    {
        for (var seat = 0; seat < runners.Length; ++seat)
        {
            if (seats[seat] is null || runners[seat] is not { } runner) continue;
            var position = runner.Position;
            foreach (var coin in coins)
            {
                if (coin is not { IsValid: true }) continue;
                var spot = coin.Position;
                var dx = spot.X - position.X;
                var dz = spot.Z - position.Z;
                if (dx * dx + dz * dz > PickupDistance * PickupDistance) continue;
                AddCoin(seat);
                MoveCoin(coin);
            }
        }
    }

    private void AddCoin(int seat)
    {
        switch (seat)
        {
        case 0: ++RedCoins; break;
        case 1: ++BlueCoins; break;
        case 2: ++GreenCoins; break;
        case 3: ++YellowCoins; break;
        }
    }

    /// <summary>
    /// Puts a taken coin somewhere new, away from where it was and from every
    /// runner. Players' screens move it in one jump, because it lands more than
    /// four meters away.
    /// </summary>
    private void MoveCoin(GameObject coin)
    {
        var old = coin.Position;
        var spot = old;
        for (var attempt = 0; attempt < 24; ++attempt)
        {
            spot = new Vector3(Random.Range(-ArenaHalfSize, ArenaHalfSize), CoinHeight,
                Random.Range(-ArenaHalfSize, ArenaHalfSize));
            if (Vector3.Distance(spot, old) > 4.5f && FarFromRunners(spot)) break;
        }
        coin.Position = spot;
    }

    private bool FarFromRunners(Vector3 spot)
    {
        foreach (var runner in runners)
            if (runner is not null && runner.Active && Vector3.Distance(runner.Position, spot) < 2f)
                return false;
        return true;
    }

    /// <summary>A runner that fell off the world goes back to its start.</summary>
    private void KeepRunnersInside()
    {
        for (var seat = 0; seat < runners.Length; ++seat)
            if (runners[seat] is { } runner && runner.Active && runner.Position.Y < -5f)
                runner.Position = starts[seat];
    }

    private int PlayerCount()
    {
        var count = 0;
        foreach (var seat in seats)
            if (seat is not null) ++count;
        return count;
    }

    /// <summary>
    /// Writes what the screen shows. These values live on the server, and Saga
    /// sends them to every player, so everyone reads the same clock and score.
    /// </summary>
    /// <remarks>
    /// Each value is written only when it changes, because every write is sent
    /// to every player.
    /// </remarks>
    private void Publish()
    {
        var round = Round.ToString();
        if (round != shownRound && Screen.Text("coin-rush.round", round)) shownRound = round;
        var seconds = (int)MathF.Ceiling(TimeLeft);
        var time = $"{seconds / 60}:{seconds % 60:00}";
        if (time != shownTime && Screen.Text("coin-rush.time", time)) shownTime = time;
        var message = Message();
        if (message != shownMessage && Screen.Text("coin-rush.message", message)) shownMessage = message;
        var scores = Scores();
        if (scores != shownScores && Screen.Text("coin-rush.scores", scores)) shownScores = scores;
    }

    private string Message() => Round switch
    {
        RoundState.Waiting when PlayerCount() == 0 => "Waiting for players",
        RoundState.Waiting => "Press Space to start",
        RoundState.Countdown => ((int)MathF.Ceiling(roundTimer)).ToString(),
        RoundState.Running => string.Empty,
        _ => Winner(),
    };

    private string Winner()
    {
        var best = -1;
        var names = new List<string>();
        for (var seat = 0; seat < seats.Length; ++seat)
        {
            if (seats[seat] is null) continue;
            var coinsTaken = CoinsOf(seat);
            if (coinsTaken > best)
            {
                best = coinsTaken;
                names.Clear();
            }
            if (coinsTaken == best) names.Add(RunnerNames[seat]);
        }
        if (best < 0) return "Round over";
        var unit = best == 1 ? "coin" : "coins";
        if (!Game.IsMultiplayer) return $"Time! You took {best} {unit}";
        return names.Count == 1
            ? $"{names[0]} wins with {best} {unit}"
            : $"{string.Join(" and ", names)} tie with {best} {unit}";
    }

    private string Scores()
    {
        var parts = new List<string>();
        for (var seat = 0; seat < seats.Length; ++seat)
            if (seats[seat] is not null) parts.Add($"{RunnerNames[seat]} {CoinsOf(seat)}");
        return parts.Count == 0 ? "No runners yet" : string.Join("   ", parts);
    }
}
