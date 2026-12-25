// SPDX-License-Identifier: MIT

using SagaEngine.Scripting;

namespace RetroRaid;

/// <summary>
/// A door that slides up into the ceiling when the raider uses it, waits,
/// and slides down again. A door with a <see cref="Key"/> opens only for a
/// raider who carries that key.
/// </summary>
public sealed class Door : SagaBehavior
{
    /// <summary>The key it needs, such as red; empty for anyone.</summary>
    [SagaSetting]
    public string Key = "";

    [SagaSetting("m", Min = 0.5, Max = 10)]
    public float Lift = 2.9f;

    [SagaSetting("m/s", Min = 0.5, Max = 10)]
    public float Speed = 3f;

    [SagaSetting("s", Min = 0.5, Max = 30)]
    public float StayOpen = 4f;

    private GameObject raider = null!;
    private float closedHeight;
    private float openTimer;
    private bool opening;

    public override void OnStart()
    {
        raider = World.Find("raider");
        closedHeight = Self.Position.Y;
    }

    public void Use(Raider by)
    {
        if (!by.HasKey(Key))
        {
            by.Say($"You need the {Key} key.", 2f);
            Self.PlaySound("door.locked");
            return;
        }
        if (!opening) Self.PlaySound("door.open");
        opening = true;
        openTimer = StayOpen;
    }

    public override void OnUpdate(float deltaTime)
    {
        if (opening)
        {
            openTimer -= deltaTime;
            // It waits while the raider stands in the doorway.
            if (openTimer <= 0f && Self.DistanceTo(raider) > 2f)
            {
                opening = false;
                Self.PlaySound("door.close");
            }
        }
        var goal = opening ? closedHeight + Lift : closedHeight;
        var position = Self.Position;
        var step = Math.Clamp(goal - position.Y, -Speed * deltaTime, Speed * deltaTime);
        if (step != 0f) Self.Position = position with { Y = position.Y + step };
    }
}
