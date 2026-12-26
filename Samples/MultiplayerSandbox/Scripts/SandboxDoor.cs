// SPDX-License-Identifier: MIT

using SagaEngine.Scripting;

namespace MultiplayerSandbox;

/// <summary>
/// The door of the yard. It slides up once someone has found the key, the
/// same for every player, and lets everyone through to the far side.
/// </summary>
public sealed class SandboxDoor : SagaBehavior
{
    /// <summary>How far the door slides up.</summary>
    [SagaSetting("m", Min = 0.5, Max = 10)]
    public float Lift = 3f;

    /// <summary>How fast it slides.</summary>
    [SagaSetting("m/s", Min = 0.5, Max = 10)]
    public float Speed = 2f;

    private float closedHeight;

    public override void OnStart()
    {
        closedHeight = Self.Position.Y;
    }

    public override void OnUpdate(float deltaTime)
    {
        var target = Shared.Get("sandbox.key") > 0 ? closedHeight + Lift : closedHeight;
        var current = Self.Position;
        var step = Math.Clamp(target - current.Y, -Speed * deltaTime, Speed * deltaTime);
        Self.Position = current with { Y = current.Y + step };
    }
}
