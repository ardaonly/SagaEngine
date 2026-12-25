// SPDX-License-Identifier: MIT

using SagaEngine.Scripting;

namespace RetroRaid;

/// <summary>
/// Something the raider picks up by walking over it: health, armor, ammo or
/// a key. It turns slowly so it is easy to spot. A pickup the raider cannot
/// use yet, such as health when health is full, stays where it is.
/// </summary>
public sealed class Pickup : SagaBehavior
{
    /// <summary>health, armor, ammo or key.</summary>
    [SagaSetting]
    public string Kind = "health";

    [SagaSetting(Min = 1, Max = 200)]
    public int Amount = 20;

    /// <summary>For a key: its name, such as red. A door that wants it names the same.</summary>
    [SagaSetting]
    public string Key = "";

    [SagaSetting("m", Min = 0.3, Max = 3)]
    public float Reach = 1.1f;

    private GameObject raider = null!;

    public override void OnStart() => raider = World.Find("raider");

    public override void OnUpdate(float deltaTime)
    {
        Self.Rotate(0f, 90f * deltaTime, 0f);
        if (Self.DistanceTo(raider) > Reach) return;
        var player = raider.Behavior<Raider>();
        if (player is null) return;
        var taken = Kind switch
        {
            "health" => player.Heal(Amount),
            "armor" => player.GiveArmor(Amount),
            "ammo" => player.GiveAmmo(Amount),
            "key" => player.GiveKey(Key),
            _ => false,
        };
        if (!taken) return;
        player.Say(Kind == "key" ? $"You picked up the {Key} key." : $"Picked up {Kind}.", 2f);
        Self.PlaySound(Kind == "key" ? "pickup.key" : "pickup.item");
        Self.Active = false;
    }
}
