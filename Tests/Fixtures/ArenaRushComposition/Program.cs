// SPDX-License-Identifier: MPL-2.0

using System.Reflection;
using ArenaRush;

static void Require(bool condition, string message)
{
    if (!condition)
    {
        throw new InvalidOperationException(message);
    }
}

static ArenaRushRoundState State(ArenaRushGameMode mode)
{
    var field = typeof(ArenaRushGameMode).GetField(
        "challenge",
        BindingFlags.Instance | BindingFlags.NonPublic);
    return (ArenaRushRoundState)(field?.GetValue(mode)
        ?? throw new InvalidOperationException("Arena Rush challenge state is unavailable."));
}

var mode = new ArenaRushGameMode();
mode.InitializeForTests(60, 100, 10, 5, 2);
Require(State(mode).Phase == ArenaRushRoundPhase.PreStart, "initial state is pre-start");

mode.StartChallenge();
var armed = State(mode);
Require(armed.Phase == ArenaRushRoundPhase.Armed, "start action arms the challenge");
Require(armed.RemainingSeconds == 60, "start action does not advance the timer");

mode.EnterChallengeStartVolume();
var running = State(mode);
Require(running.Phase == ArenaRushRoundPhase.Running, "start-volume entry starts an armed challenge");

mode.EnterChallengeStartVolume();
Require(State(mode) == running, "repeated start-volume entry is idempotent");

mode.FocusLost();
var paused = State(mode);
Require(paused.Phase == ArenaRushRoundPhase.Suspended, "focus loss pauses the challenge");
mode.FocusLost();
mode.OnUpdate(10);
Require(State(mode) == paused, "focus changes and updates cannot resume the timer");
mode.Resume();
Require(State(mode) == running, "explicit resume restores game state");
mode.Resume();
Require(State(mode) == running, "a stale resume event has no effect");

var unarmedMode = new ArenaRushGameMode();
unarmedMode.InitializeForTests(60, 100, 10, 5, 2);
unarmedMode.EnterChallengeStartVolume();
Require(
    State(unarmedMode).Phase == ArenaRushRoundPhase.PreStart,
    "start-volume entry cannot bypass arming");

var timed = new ArenaRushGameMode();
timed.InitializeForTests(1, 100, 10, 5, 0.5);
timed.StartChallenge();
timed.EnterChallengeStartVolume();
timed.OnUpdate(1);
Require(State(timed).Phase == ArenaRushRoundPhase.Timeout, "fixed delta reaches timeout");
timed.Restart();
Require(State(timed).Phase == ArenaRushRoundPhase.PreStart, "restart resets terminal state");

var winning = new ArenaRushGameMode();
winning.InitializeForTests(60, 20, 20, 5, 0.5);
winning.StartChallenge();
winning.EnterChallengeStartVolume();
winning.CollectCore01();
Require(State(winning).Phase == ArenaRushRoundPhase.Won, "authored core value reaches target");

Console.WriteLine("Arena Rush composition managed tests passed");
