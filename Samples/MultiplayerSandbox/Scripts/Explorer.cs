// SPDX-License-Identifier: MIT

using SagaEngine.Scripting;

namespace MultiplayerSandbox;

/// <summary>
/// The character every player gets. It lives in the Player Template, so each
/// player who joins walks their own copy from a player start with W A S D and
/// jumps with Space. It carries no [Server] or [Client] mark, so it runs on
/// the machine of the player who owns it, and the main camera follows it on
/// that player's screen.
/// </summary>
public sealed class Explorer : SagaBehavior
{
    /// <summary>How fast the explorer walks.</summary>
    [SagaSetting("m/s", Min = 1, Max = 20)]
    public float MoveSpeed = 6;

    /// <summary>How high one jump goes.</summary>
    [SagaSetting("m", Min = 0, Max = 10)]
    public float JumpHeight = 1.2f;

    /// <summary>Below this height the explorer has fallen off the yard.</summary>
    [SagaSetting("m", Min = -100, Max = 0)]
    public float FallHeight = -20;

    private GameObject? view;
    private Vector3 viewOffset;
    private Vector3 start;

    public override void OnStart()
    {
        start = Self.Position;
        view = World.Find("main-camera");
        if (view.IsValid)
        {
            viewOffset = view.Position - Self.Position;
        }
    }

    public override void OnUpdate(float deltaTime)
    {
        WalkWithInput(MoveSpeed, JumpHeight);
        if (Self.Position.Y < FallHeight)
        {
            Self.Position = start;
        }
        if (view is { IsValid: true })
        {
            view.Position = Self.Position + viewOffset;
        }
    }
}
