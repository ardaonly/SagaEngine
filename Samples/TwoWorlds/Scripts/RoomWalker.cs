// SPDX-License-Identifier: MIT

using SagaEngine.Scripting;

namespace TwoWorlds;

/// <summary>
/// The player inside the house, seen from above and behind: W A S D or the
/// arrow keys walk, Space jumps, and the camera follows. Coming in by the
/// meadow's door, it starts at the house's front door.
/// </summary>
public sealed class RoomWalker : SagaBehavior
{
    /// <summary>How fast the player walks.</summary>
    [SagaSetting("m/s", Min = 1, Max = 15)]
    public float WalkSpeed = 4.5f;

    /// <summary>How high one jump goes.</summary>
    [SagaSetting("m", Min = 0, Max = 3)]
    public float JumpHeight = 1;

    private GameObject? view;
    private Vector3 viewOffset;

    public override void OnStart()
    {
        view = World.Find("main-camera");
        if (view.IsValid) viewOffset = view.Position - Self.Position;
        // Step in past the door, so the camera starts looking at the room.
        if (ArriveAtEntry()) Self.Position += new Vector3(0, 0, -1.2f);
        if (view.IsValid) view.Position = Self.Position + viewOffset;
    }

    public override void OnUpdate(float deltaTime)
    {
        WalkWithInput(WalkSpeed, JumpHeight);
        if (view is { IsValid: true })
            view.Position = Vector3.Lerp(view.Position, Self.Position + viewOffset, 6 * deltaTime);
    }
}
