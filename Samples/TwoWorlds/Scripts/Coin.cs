// SPDX-License-Identifier: MIT

using SagaEngine.Scripting;

namespace TwoWorlds;

/// <summary>
/// A coin the player picks up by walking into it. The count of coins is a
/// shared value, so it goes along from the meadow into the house and back,
/// and a coin once taken stays taken when the player comes back to its scene.
/// </summary>
public sealed class Coin : SagaBehavior
{
    /// <summary>This coin's own name, which remembers that it was taken.</summary>
    [SagaSetting]
    public string Key = "coin";

    /// <summary>How close the player comes to pick it up.</summary>
    [SagaSetting("m", Min = 0, Max = 5)]
    public float PickupDistance = 0.9f;

    public override void OnStart()
    {
        if (Shared.Get("taken." + Key) > 0) Self.Destroy();
    }

    public override void OnUpdate(float deltaTime)
    {
        if (!IsNear("player", PickupDistance)) return;
        Shared.Set("taken." + Key, 1);
        Shared.Change("coins", 1);
        Log.Info("Coins: " + Shared.Get("coins") + " of 3");
        Self.Destroy();
    }
}
