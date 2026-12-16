// SPDX-License-Identifier: MIT

using SagaEngine.Scripting;

namespace CoinRushArena;

/// <summary>
/// The line at the bottom of each player's screen. [Client]
public sealed class CoinRushHud : SagaBehavior
{
    private readonly GameObject?[] runners = new GameObject?[4];
    private bool ready;
    private string? shown;

    public override void OnUpdate(float deltaTime)
    {
        if (Input.IsPressed("Exit")) Context.Runtime.RequestExit();
        var line = Describe();
        if (line != shown && Screen.Text("coin-rush.you", line)) shown = line;
    }

    private string Describe()
    {
        if (!ready)
        {
            ready = true;
            runners[0] = World.Find("runner-red");
            runners[1] = World.Find("runner-blue");
            runners[2] = World.Find("runner-green");
            runners[3] = World.Find("runner-yellow");
        }
        var game = World.Find("game").Behavior<CoinRushGame>();
        var mine = Game.LocalPlayer?.Character;
        if (game is null || mine is null) return "You are watching";
        for (var seat = 0; seat < runners.Length; ++seat)
        {
            var runner = runners[seat];
            if (runner is null || !mine.Is(runner)) continue;
            var coins = game.CoinsOf(seat);
            return $"You are {CoinRushGame.RunnerNames[seat]}: {coins} {(coins == 1 ? "coin" : "coins")}";
        }
        return "You are watching";
    }
}
