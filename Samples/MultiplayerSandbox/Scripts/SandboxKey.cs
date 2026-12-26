// SPDX-License-Identifier: MIT

using SagaEngine.Scripting;

namespace MultiplayerSandbox;

/// <summary>
/// The key in the middle of the yard. The first explorer to touch it takes
/// it for everyone: the game number "sandbox.key" turns to 1 on every
/// player's machine, the key disappears and the door opens.
/// </summary>
public sealed class SandboxKey : SagaBehavior
{
    public override void OnStart()
    {
        Shared.Set("sandbox.key", 0);
    }

    public override void OnTouch(GameObject other)
    {
        if (Shared.Get("sandbox.key") > 0)
        {
            return;
        }
        Shared.Set("sandbox.key", 1);
        Log.Info("An explorer found the key. The door is open for everyone.");
    }

    public override void OnUpdate(float deltaTime)
    {
        Self.Visible = Shared.Get("sandbox.key") == 0;
    }
}
