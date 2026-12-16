// SPDX-License-Identifier: MIT

using SagaEngine.Scripting;

namespace CoinRushArena;

/// <summary>
/// A runner one player moves. It carries no [Server] or [Client] mark, so it
/// runs where its object is owned: on the machine of the player the game
/// handed it to. That player moves it at once, without waiting for the
/// server, and the server checks every move before taking it.
/// </summary>
/// <remarks>
/// Every line of OnUpdate is a block, so this behavior also opens as blocks.
/// </remarks>
public sealed class Runner : SagaBehavior
{
    public override void OnUpdate(float deltaTime)
    {
        // A runner nobody plays is switched off by the game.
        if (!Self.Active) return;
        WalkWithInput(6f, 0f);
        if (Input.IsPressed("Start")) AskToStart();
    }

    /// <summary>
    /// Runs on the server. Only the player who owns this runner may call it,
    /// so nobody can act through someone else's runner.
    /// </summary>
    [Rpc.Server]
    public void AskToStart()
    {
        if (Rpc.Relay(this)) return;
        World.Find("game").Behavior<CoinRushGame>()?.StartRound();
    }
}
