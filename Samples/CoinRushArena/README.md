# Coin Rush Arena

Coin Rush Arena is a playable sample licensed under the MIT License; see `../LICENSE`.

Up to four players race around a walled arena for 60 seconds and pick up spinning coins. The same project runs alone on one machine, on a self-hosted server with friends, or as an exported game that ships its own server.

## What it shows

- **The server owns the rules.** `Scripts/CoinRushGame.cs` is marked `[Server]`. It seats players, runs the round clock, decides who reached a coin and moves the coin somewhere new. A player's machine never runs it, so a player cannot give themselves points.
- **Each player owns one runner.** When a player joins, the game hands them a runner with `player.Character = runner`. `Scripts/Runner.cs` has no side attribute, so it runs on the machine that owns that runner. The server checks every move it reports against the speed limit.
- **The score reaches everyone.** The round state, time and the four coin counts are `[Sync]` fields on the game. The server sends them whenever they change, and players who join late get the current values.
- **A player asks, the server decides.** Pressing Start calls `AskToStart`, a `[Rpc.Server]` method. It runs on the server, which ignores it while a round is already running.
- **Each screen is personal.** `Scripts/CoinRushHud.cs` is marked `[Client]`, so every player sees their own colour and coin count under the shared scoreboard.

## Play it

- **Alone:** press Play in the editor. You are the red runner and the round has no rivals.
- **With others on one computer:** choose Play > Server + 2 Players. The editor starts a server and two player windows.
- **With friends:** export the game. The exported folder has a `Server` folder with start and stop scripts and `server-settings.txt` (port 27015). Start the server and give friends the join code it shows; each friend opens the game with `Join` and types it. If the server says the router would not forward the port, forward it by hand.

Controls: WASD or the arrow keys move, Space starts a round, Escape leaves. A gamepad works too.

## Files

Source truth is `CoinRushArena.sagaproj`, `Scenes/CoinRushArena.sagascene`, `Input/Input.saga.json`, the three scripts under `Scripts/`, the primitive asset sources under `Assets/` and the HUD under `Content/UI/`. `SagaPackage.lock` is the only tracked GeneratedState exception. Build products belong under ignored `Build/`.

## Limits

- Runners pass through each other; only the walls and floor block them.
- A fifth player joins as a watcher with no runner.
- Objects created while the game runs are not shared over the network, so the sample moves its six coins instead of spawning new ones.
