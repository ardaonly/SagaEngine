// SPDX-License-Identifier: MIT

using SagaEngine.Scripting;

namespace TwoWorlds;

/// <summary>
/// A door to another scene of the game, 2D or 3D: when the player walks into
/// it, the game goes to To Scene, and the player arrives there at the object
/// called Arrive At, such as that scene's door back here. The screen fades
/// on the way. Empty Arrive At puts the player where the scene starts it.
/// </summary>
public sealed class SceneDoor : SagaBehavior
{
    /// <summary>The scene the door leads to, by its file name, such as House.</summary>
    [SagaSetting]
    public string ToScene = "House";

    /// <summary>The name of the object the player arrives at there.</summary>
    [SagaSetting]
    public string ArriveAt = "";

    /// <summary>How close the player comes to go through.</summary>
    [SagaSetting("m", Min = 0, Max = 5)]
    public float EnterDistance = 1;

    private bool looked;
    private bool ready;

    public override void OnUpdate(float deltaTime)
    {
        var near = IsNear("player", EnterDistance);
        // A player who arrives at this door goes through only after
        // stepping away from it, so it does not go straight back.
        if (!looked)
        {
            looked = true;
            ready = !near;
            return;
        }
        if (!near)
        {
            ready = true;
            return;
        }
        if (!ready || string.IsNullOrEmpty(ToScene)) return;
        ready = false;
        World.LoadScene(ToScene, ArriveAt);
    }
}
