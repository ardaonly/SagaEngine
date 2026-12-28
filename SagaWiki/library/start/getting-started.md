# Your first game

This page takes you from the download to your own change in a game, then
to a project of your own. It needs about ten minutes and no programming.

## Get Saga

Download the editor for your platform from the
[README](../../../README.md#try-saga). The builds come from the latest
successful run on `main`, so they are development builds.

1. Extract the whole download, including any archive inside it.
2. Keep the folders beside `bin` where they are.
3. Start `bin/Saga.exe` on Windows or `./bin/Saga` on Linux. The Windows
   installer puts Saga in the Start menu instead.

Saga opens on **Home**, with **Projects**, **Learn** and **Settings** in the
sidebar.

> [!TIP]
> If Saga will not open a project or Play stays gray, run
> `SagaCheck --setup` from the same `bin` folder. It walks through what a new
> creator does first, stops at the first step that fails and says what to do.
> See [Play and Saga Check](../make/play-and-check.md).

## Change a door

[Starter Arena](../../../Samples/StarterArena/) has a door that rises when
you press <kbd>E</kbd>.

1. In **Learn**, choose **Start first game**, name your copy and press
   **Create project**. The **First game guide** in the status bar stays with
   you while you edit.
2. Press <kbd>F5</kbd> to play. Press <kbd>E</kbd> to raise the door, and
   again to close it.
3. Stop the game. Select the door, open its behavior in the Code Box and set
   `Speed` to `5.0` in **Values**. You can also change `2.5f` to `5f` in
   `DoorController.cs` on the **C#** tab.
4. Save and play again. The door travels the same distance in half the time.

The key comes from the project's [input map](../scripting/input-maps.md),
which binds <kbd>E</kbd> to an action called `Interact`. The script only asks
whether `Interact` happened, so you can change the key without touching the
door.

## Start your own project

On **Projects**, choose **3D** for models and depth or **2D** for sprites and a
flat camera. Give the project a name and a folder (the default is
`Documents/Saga Projects`). Saga makes the project, opens it and puts Sagox,
Saga's mascot, in the first scene: as a 3D model behind the player start in a
3D project, or as a two-meter sprite in a 2D one.

From there:

1. Open the Kit on the left and double-click **Player** under Gameplay. Press
   <kbd>F5</kbd>: you can walk with <kbd>W</kbd> <kbd>A</kbd> <kbd>S</kbd>
   <kbd>D</kbd>.
2. Add a **Coin** and a **Goal Flag**. Each part brings the C# that runs it:
   the coin spins, and when the player comes within a meter it adds one to
   the shared `coins` count and disappears.
3. Select the coin. In the Code Box, **Values** shows its pickup distance and
   **Blocks** shows its behavior. Change 180 in "turn 0 180 0 degrees each
   second" and play again.

[The Kit](../make/kit.md) lists the parts and templates you can start from.

## Try multiplayer

In **Learn**, choose **Create local race** to make a copy of
[Coin Rush Arena](../../../Samples/CoinRushArena/). Pick
**Server + 2 Players** from the arrow beside **Play**, then press **Play**.
Press <kbd>Space</kbd> to start a round and race for coins in one window
while the score changes in both.

[Multiplayer games](../multiplayer/multiplayer.md) shows how the sample's
server decides who reached a coin.

## Share it

**File > Export Game…** builds the game into its own folder, with an
optional ZIP beside it. A friend unpacks the ZIP and starts the game's
executable; nothing else needs to be installed. See
[Exporting a game](../ship/export.md).
