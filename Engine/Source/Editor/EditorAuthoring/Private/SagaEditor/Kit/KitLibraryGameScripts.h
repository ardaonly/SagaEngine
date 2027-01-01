// SPDX-License-Identifier: MPL-2.0
/// @file KitLibraryGameScripts.h
/// @brief The C# behind the Library's game rules, races, screens, music and
///        lights. Private to KitLibrary.cpp.

#pragma once

namespace SagaEditor::KitLibraryDetail
{

constexpr const char* kSpawnPoint = R"cs(using SagaEngine.Scripting;

/// <summary>
/// Where the player starts: when Play begins the player is put here, and
/// dangers send it back here until it reaches a checkpoint. The pad hides
/// in Play.
/// </summary>
public sealed class SpawnPoint : SagaBehavior
{
    private bool placed;

    public override void OnStart()
    {
        Self.Visible = false;
    }

    public override void OnUpdate(float deltaTime)
    {
        // Runs once, after the player has set its own start, so this one wins.
        var player = World.Find("player");
        if (placed || !player.IsValid)
        {
            return;
        }
        placed = true;
        var at = Self.WorldPosition + new Vector3(0, 1, 0);
        player.Position += at - player.WorldPosition;
        Shared.Set("start.x", player.Position.X);
        Shared.Set("start.y", player.Position.Y);
        Shared.Set("start.z", player.Position.Z);
        Shared.Set("start.set", 1);
    }
}
)cs";

constexpr const char* kFinishLine = R"cs(using SagaEngine.Scripting;

/// <summary>
/// The end of a race: crossing it tells how long the run took, sends
/// "goal", and keeps the best time of this session in "best.time".
/// </summary>
public sealed class FinishLine : SagaBehavior
{
    /// <summary>How close the player comes to finish.</summary>
    [SagaSetting("m", Min = 0, Max = 10)]
    public float ReachDistance = 2;

    private float time;
    private bool done;

    public override void OnStart()
    {
        Self.Color = Color.White;
    }

    public override void OnUpdate(float deltaTime)
    {
        if (done)
        {
            return;
        }
        time += deltaTime;
        if (!IsNear("player", ReachDistance))
        {
            return;
        }
        done = true;
        Self.Color = Color.Green;
        var best = Shared.Get("best.time");
        if (best == 0 || time < best)
        {
            Shared.Set("best.time", time);
        }
        Broadcast("goal");
        EndRound();
        PlaySound("saga.win");
        Say("Finished in " + time.ToString("0.0") + " s! Best: " + Shared.Get("best.time").ToString("0.0") + " s");
    }
}
)cs";

constexpr const char* kRoundTimer = R"cs(using SagaEngine.Scripting;

/// <summary>
/// Gives the round a time limit, kept in the shared "time.left". When it
/// runs out it sends "time-up", tells the score and starts the scene again.
/// It hides in Play.
/// </summary>
public sealed class RoundTimer : SagaBehavior
{
    /// <summary>How long a round lasts.</summary>
    [SagaSetting("s", Min = 5, Max = 3600)]
    public float Seconds = 60;

    /// <summary>Starts the scene again this long after time is up; 0 never does.</summary>
    [SagaSetting("s", Min = 0, Max = 30)]
    public float RestartAfter = 4;

    private bool over;
    private float wait;
    private int shown = -1;

    public override void OnStart()
    {
        Self.Visible = false;
        Shared.Set("time.left", Seconds);
    }

    public override void OnUpdate(float deltaTime)
    {
        if (over)
        {
            wait -= deltaTime;
            if (RestartAfter > 0 && wait <= 0)
            {
                World.RestartScene();
            }
            return;
        }
        if (Received("goal") || IsRoundOver)
        {
            over = true;
            wait = RestartAfter;
            return;
        }
        Shared.Change("time.left", -deltaTime);
        var left = (int)System.MathF.Ceiling(Shared.Get("time.left"));
        if (left != shown && (left % 10 == 0 || left <= 5) && left > 0)
        {
            if (left <= 5) PlaySound("saga.click");
            Say(left + " seconds left");
        }
        shown = left;
        if (Shared.Get("time.left") <= 0)
        {
            over = true;
            wait = RestartAfter;
            Broadcast("time-up");
            EndRound();
            PlaySound("saga.lose");
            Say("Time's up! Coins: " + Shared.Get("coins"));
        }
    }
}
)cs";

constexpr const char* kCoinGoal = R"cs(using SagaEngine.Scripting;

/// <summary>
/// Wins the game once the player has collected enough coins: it sends
/// "goal", which also stops a Round Timer. It hides in Play.
/// </summary>
public sealed class CoinGoal : SagaBehavior
{
    /// <summary>How many coins win.</summary>
    [SagaSetting(Min = 1, Max = 1000)]
    public int CoinsToWin = 10;

    private bool won;

    public override void OnStart()
    {
        Self.Visible = false;
        Say("Collect " + CoinsToWin + " coins!");
    }

    public override void OnUpdate(float deltaTime)
    {
        if (!won && Shared.Get("coins") >= CoinsToWin)
        {
            won = true;
            Broadcast("goal");
            EndRound();
            PlaySound("saga.win");
            Say("You win! " + CoinsToWin + " coins collected.");
        }
    }
}
)cs";

constexpr const char* kLives = R"cs(using SagaEngine.Scripting;

/// <summary>
/// A danger costs one life. In multiplayer the last life sends just that
/// player back to their start with fresh lives. Solo play restarts the scene.
/// </summary>
[Server]
public sealed class Lives : SagaBehavior
{
    /// <summary>How many lives the player starts with.</summary>
    [SagaSetting(Min = 1, Max = 99)]
    public int StartLives = 3;

    private float seenFalls;
    private bool over;
    private bool individual;
    private float wait;

    public override void OnStart()
    {
        Self.Visible = false;
        individual = StartPlayerLives(StartLives);
        if (individual) return;
        Shared.Set("lives", StartLives);
        seenFalls = Shared.Get("falls");
    }

    public override void OnUpdate(float deltaTime)
    {
        if (individual) return;
        if (over)
        {
            wait -= deltaTime;
            if (wait <= 0)
            {
                World.RestartScene();
            }
            return;
        }
        var falls = Shared.Get("falls");
        if (falls <= seenFalls)
        {
            return;
        }
        Shared.Change("lives", -(falls - seenFalls));
        seenFalls = falls;
        if (Shared.Get("lives") > 0)
        {
            Say("Lives left: " + Shared.Get("lives"));
            return;
        }
        over = true;
        wait = 3;
        Broadcast("game-over");
        EndRound();
        PlaySound("saga.lose");
        Say("Game over! Coins: " + Shared.Get("coins"));
    }
}
)cs";

constexpr const char* kGameRules = R"cs(using SagaEngine.Scripting;

/// <summary>
/// The rules of the whole game. No player owns the Game object, so in a
/// game with many players this runs once, on the server. The game numbers
/// set here start the game, and every player reads the same ones.
/// </summary>
public sealed class GameRules : SagaBehavior
{
    public override void OnStart()
    {
    }
}
)cs";

constexpr const char* kGameScreen = R"cs(using System;
using SagaEngine.Scripting;

/// <summary>
/// What the player sees on the game screen while playing: the numbers the
/// Kit's parts keep, such as coins, lives and time, in the top left corner,
/// and what the game says, such as "You win!", in the middle. Saga adds a
/// line here for each Kit part that keeps a number.
/// </summary>
public sealed class GameScreen : SagaBehavior
{
    public override void OnStart()
    {
        Screen.Text("saga.values", "shown");
    }

    public override void OnUpdate(float deltaTime)
    {
        Screen.Text("saga.say", Said);
    }
}
)cs";

constexpr const char* kRacer = R"cs(using SagaEngine.Scripting;

/// <summary>
/// A racer for a game with several players: each player gets a copy of it
/// at a player start, and moves their own with W A S D and Space. The main
/// camera follows it on its player's screen. Falling off the track sends it
/// back to its own checkpoint or starting position.
/// </summary>
[PlayerCharacter]
public sealed class Racer : SagaBehavior
{
    /// <summary>How fast the racer runs.</summary>
    [SagaSetting("m/s", Min = 1, Max = 20)]
    public float MoveSpeed = 7;

    /// <summary>How high one jump goes.</summary>
    [SagaSetting("m", Min = 0, Max = 10)]
    public float JumpHeight = 1.6f;

    /// <summary>Below this height the racer has fallen off the track.</summary>
    [SagaSetting("m", Min = -100, Max = 0)]
    public float FallHeight = -20;

    private GameObject? view;
    private Vector3 viewOffset;
    private Vector3 start;
    private bool finished;

    public override void OnStart()
    {
        start = Self.Position;
        view = World.Find("main-camera");
        if (view.IsValid)
        {
            viewOffset = view.Position - Self.Position;
        }
    }

    public override void OnTouch(GameObject other)
    {
        if (finished || !other.Is("finish"))
        {
            return;
        }
        finished = true;
        Say("You crossed the finish line after " + Shared.Get("race.time").ToString("0.0") + " s!");
    }

    public override void OnUpdate(float deltaTime)
    {
        WalkWithInput(MoveSpeed, JumpHeight);
        if (Self.Position.Y < FallHeight)
        {
            Self.Position = LastCheckpointOrStart(start);
        }
        if (view is { IsValid: true })
        {
            view.Position = Self.Position + viewOffset;
        }
    }
}
)cs";

constexpr const char* kRaceFinish = R"cs(using SagaEngine.Scripting;

/// <summary>
/// The end of a race for several players. It keeps the race's clock in the
/// game number "race.time" and counts who is home in "race.finished", so
/// every player sees the same. The first racer to touch it wins the race:
/// it turns green and sends "race-won".
/// </summary>
public sealed class RaceFinish : SagaBehavior
{
    public override void OnStart()
    {
        Self.Color = Color.White;
        Shared.Set("race.time", 0);
        Shared.Set("race.finished", 0);
    }

    public override void OnTouch(GameObject other)
    {
        Shared.Change("race.finished", 1);
        if (Shared.Get("race.finished") == 1)
        {
            Self.Color = Color.Green;
            Broadcast("race-won");
            EndRound();
            Say("The race is won in " + Shared.Get("race.time").ToString("0.0") + " s!");
        }
    }

    public override void OnUpdate(float deltaTime)
    {
        if (Shared.Get("race.finished") == 0)
        {
            Shared.Change("race.time", deltaTime);
        }
    }
}
)cs";

constexpr const char* kRestartKey = R"cs(using SagaEngine.Scripting;

/// <summary>
/// Starts the scene again when the player presses R, for a quick retry.
/// It hides in Play.
/// </summary>
public sealed class RestartKey : SagaBehavior
{
    public override void OnStart()
    {
        Self.Visible = false;
    }

    public override void OnUpdate(float deltaTime)
    {
        if (Input.IsPressed("Restart"))
        {
            World.RestartScene();
        }
    }
}
)cs";

constexpr const char* kBackgroundMusic = R"cs(using SagaEngine.Scripting;

/// <summary>
/// Plays music while the game runs, round and round. The music goes on into
/// the next scene; a scene with other music switches to it there. It hides
/// in Play.
/// </summary>
public sealed class BackgroundMusic : SagaBehavior
{
    /// <summary>The sound to play, such as saga.music or a music file dropped into the scene.</summary>
    [SagaSetting]
    public string Music = "saga.music";

    private static int playing;
    private static string playingMusic = "";

    public override void OnStart()
    {
        Self.Visible = false;
        if (playingMusic == Music && Sound.IsPlaying(playing)) return;
        Sound.Stop(playing);
        playing = Sound.Play(Music);
        playingMusic = Music;
    }
}
)cs";

constexpr const char* kTitleScreen = R"cs(using SagaEngine.Scripting;

/// <summary>
/// The game's first screen: shows its name until the player presses Space,
/// then goes to the scene where the game begins. Put it in a scene of its
/// own and make that the start scene. It hides in Play.
/// </summary>
public sealed class TitleScreen : SagaBehavior
{
    /// <summary>The game's name, shown in the middle of the screen.</summary>
    [SagaSetting]
    public string Title = "My Game";

    /// <summary>The scene the game begins in, by its name, such as Level 1.</summary>
    [SagaSetting]
    public string ToScene = "Main";

    private bool going;

    public override void OnStart()
    {
        Self.Visible = false;
    }

    public override void OnUpdate(float deltaTime)
    {
        if (going) return;
        if (Every(2)) Say(Title + ". Press Space to play!", 2.2f);
        if (!Input.IsPressed("Jump") || string.IsNullOrEmpty(ToScene)) return;
        going = true;
        PlaySound("saga.click");
        Say("", 0);
        World.LoadScene(ToScene);
    }
}
)cs";

constexpr const char* kDayNightCycle = R"cs(using SagaEngine.Scripting;

/// <summary>
/// Turns the sun across the sky: the light it is on goes around once in a
/// day's length, so the scene passes from morning through night.
/// </summary>
public sealed class DayNightCycle : SagaBehavior
{
    /// <summary>How long one whole day takes.</summary>
    [SagaSetting("s", Min = 10, Max = 3600)]
    public float DayLength = 120;

    public override void OnUpdate(float deltaTime)
    {
        Self.Rotate(360 / DayLength * deltaTime, 0, 0);
    }
}
)cs";

constexpr const char* kFlickeringLight = R"cs(using SagaEngine.Scripting;

/// <summary>
/// Makes its light flicker like a candle or a broken lamp: it keeps going
/// dim and bright, and now and then blinks off.
/// </summary>
public sealed class FlickeringLight : SagaBehavior
{
    /// <summary>How often it changes, in times a second.</summary>
    [SagaSetting(Min = 1, Max = 30)]
    public float Speed = 8;

    private float brightest;

    public override void OnStart()
    {
        brightest = Self.LightIntensity;
    }

    public override void OnUpdate(float deltaTime)
    {
        if (Every(1 / Speed))
        {
            var level = Random.Chance(0.08f) ? 0.05f : Random.Range(0.55f, 1f);
            Self.LightIntensity = brightest * level;
        }
    }
}
)cs";

} // namespace SagaEditor::KitLibraryDetail
