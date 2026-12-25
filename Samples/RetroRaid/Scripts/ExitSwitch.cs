// SPDX-License-Identifier: MIT

using SagaEngine.Scripting;

namespace RetroRaid;

/// <summary>
/// The switch at the end of a level. Using it lights it up, shows the
/// raider's kills and, after a moment, opens <see cref="NextLevel"/>. With no
/// next level the game is won.
/// </summary>
public sealed class ExitSwitch : SagaBehavior
{
    /// <summary>The scene to open next, by its file name; empty for the last level.</summary>
    [SagaSetting]
    public string NextLevel = "";

    private float leaveTimer = -1f;
    private int monsters;

    // Dead monsters switch themselves off, so they are counted while all still stand.
    public override void OnStart() => monsters = World.Query<Monster>().Count;

    public void Use(Raider by)
    {
        if (leaveTimer >= 0f) return;
        Self.Color = new Color(0.3f, 1f, 0.4f, 1f);
        Self.PlaySound("exit.switch");
        var text = string.IsNullOrEmpty(NextLevel) ? "You won!" : "Level complete.";
        by.Say($"{text} Kills: {by.Kills} of {monsters}.", 10f);
        leaveTimer = 2.5f;
    }

    public override void OnUpdate(float deltaTime)
    {
        if (leaveTimer < 0f) return;
        leaveTimer -= deltaTime;
        if (leaveTimer > 0f) return;
        leaveTimer = float.MaxValue;
        if (!string.IsNullOrEmpty(NextLevel)) World.LoadScene(NextLevel);
    }
}
