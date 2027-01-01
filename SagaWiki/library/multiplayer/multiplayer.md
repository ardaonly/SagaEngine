# Multiplayer games

In a Saga multiplayer game the server owns the rules, each player owns their
own character, and marked fields reach every player by themselves. The same
project plays alone, with a server and two windows on one computer, and as an
exported game with its own server.

## The model in four lines

1. **The server decides.** A behavior marked `[Server]` runs only on the
   server, so a player cannot give themselves points.
2. **Players move their own character.** A behavior with no mark runs where
   its object is owned. The server hands a player a character, and that
   player moves it at once, without waiting for the server.
3. **`[Sync]` fields reach everyone.** The machine that runs the behavior for
   real sends each change; everyone else receives it, and players who join
   late get the current value.
4. **A player asks, the server answers.** A method marked `[Rpc.Server]`
   called on a player's machine runs on the server instead.

Offline, there is no server: your machine runs every behavior, so the same
game works alone without changes.

## Where a behavior runs

| Mark | Runs on |
| --- | --- |
| `[Server]` | Only the server, even on an object a player owns. Rules, scores, round clocks. |
| `[Client]` | Every player's machine, never the server. A score display, a sound, the player's own screen. |
| none | The machine that owns the object: the player it was handed to, or the server. |

`Game.IsServer`, `Game.IsClient` and `Game.IsMultiplayer` tell a behavior
where it is running.

The same questions are blocks, in Game:

| Block | C# |
| --- | --- |
| if this is the server | `if (Game.OnServer()) { }` |
| if this is a player's screen | `if (Game.OnPlayerScreen()) { }` |
| if playing online | `if (Game.Online()) { }` |
| if at least 2 players are here | `if (Game.HasPlayers(2)) { }` |
| if fewer than 2 players are here | `if (Game.HasFewerPlayers(2)) { }` |
| if this is mine | `if (IsMine()) { }` |
| if a player moves this object | `if (IsPlayerMoved()) { }` |

**if this is mine** is true on the machine that moves the object, so a
player's controls inside it move only their own character.

Four more Game blocks reach across the network. Only the server sends to
everyone, so no player can start something on the other players' machines:

| Block | C# | What it does |
| --- | --- | --- |
| send "round-over" to every player | `SendToEveryone("round-over");` | Every machine receives it, as with broadcast. |
| send "open-door" to the server | `SendToServer("open-door");` | The server receives it: a player asks, the server decides. |
| say "Round 2!" on every screen | `SayToEveryone("Round 2!");` | Every player sees the words, as with say. |
| give this object back to the server | `GiveBackToServer();` | No player moves it any more; the server does. |

"when I receive" picks up a message sent either way. On a player's
machine, the server-only blocks do nothing and say so once in the console.

## Giving players a character

`OnPlayerJoined` runs when someone joins, on the machines where the behavior
runs. Offline it runs once, for you. Hand the player an object by setting
`player.Character`:

```csharp
[Server]
public sealed class Seats : SagaBehavior
{
    public override void OnPlayerJoined(Player player)
    {
        var runner = World.Find("runner-" + Game.Players.Count);
        runner.Active = true;
        player.Character = runner;
        Log.Info($"{player.Name} joined.");
    }
}
```

When the player leaves, the server takes their character back and
`OnPlayerLeft` runs. A `Player` has an `Id` (never 0, which is the server), a
`Name`, `IsLocal` and `Ping`. `Game.Players`, `Game.LocalPlayer` and
`Game.OwnerOf(object)` find them.

The **Player Template** in a scene does this for you: every player who joins
gets their own copy of the object in it, at one of the player starts. The
Race for Two template works this way.

## Keeping values the same

```csharp
[Sync] public RoundState Round;
[Sync] public float TimeLeft = 60;
[Sync] public int RedCoins;
```

`[Sync]` fields and RPC arguments can be a number, text, true or false,
`Vector3`, `Color`, `GameObject`, `Player`, an enum, `byte[]`, or your own type
that implements `INetSerializable`. Game numbers
(`Shared`, the "for every player" variables of the blocks) are synced too:
the server keeps them and passes each change on, and two players adding to
the score at the same moment both count.

## Calling another machine

Mark the method, then make its first line `Rpc.Relay`. On the machine that
should not run it, the call is sent on and the method stops there:

```csharp
[Rpc.Server]
public void AskToStart()
{
    if (Rpc.Relay(this)) return;
    // Only the server gets here.
    World.Find("game").Behavior<CoinRushGame>()?.StartRound();
}
```

| Mark | Runs on |
| --- | --- |
| `[Rpc.Server]` | The server. |
| `[Rpc.Owner]` | The machine that owns the object. |
| `[Rpc.All]` | The server and every player, the caller included. |

By default only the player who owns the object may call its RPCs, so nobody
can act through someone else's character. `[Rpc.Server(AnyPlayer = true)]`
lets any player call it, and `Rpc.Caller` says who did.
`Reliable = false` sends a frequent, unimportant call without waiting for it
to arrive.

## Trying it on one computer

Choose **Server + 2 Players** from the arrow beside **Play**. The editor
starts a server without a window and two player windows, each with its own
log. Editor tests never touch your router.

The [Coin Rush Arena](../../../Samples/CoinRushArena/) sample is the
reference: `CoinRushGame.cs` is the `[Server]` rules, `Runner.cs` the player's
character and `CoinRushHud.cs` the `[Client]` screen. Learn's
**Create local race** makes a copy of it. The
[Multiplayer Sandbox](../../../Samples/MultiplayerSandbox/) is a smaller yard
where a key picked up in one window opens a door for everyone.

## Scenes in multiplayer

Only the server switches scenes. Every player follows and gets the new
scene's world, and players who join later start in it. A player's own
`World.LoadScene` is ignored with a line in the log. `OnPlayerJoined` runs
again in the new scene for each player.

## Finding out what a game sends

- `--net-cost` on a server or client writes what each object and behavior
  sends, once a second.
- **Player range** sends each player only the objects within that many meters
  of their character; 0, the default, sends everything.
- `--record-net <file>` records a server or a client, and
  `--replay-net <file>` with `--net-tick <tick>` lets you look at the
  recording offline.

## What is not there yet

- Objects created while the game runs are not shared over the network. Place
  the objects you need in the scene and move them, as Coin Rush Arena does
  with its coins.
- There is no encryption or account system; anyone who has the address or the
  join code can join. Host games for people you know.

[Hosting and joining](hosting.md) explains how to run the server of an
exported game and how friends join it.
