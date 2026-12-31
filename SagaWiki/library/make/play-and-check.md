# Play and Saga Check

**Play** runs your game in its own window, the way a player will see it.
**Saga Check** runs it without a window for a moment and lists everything that
would stop it or that it left out. Both use the same steps, so they never
disagree.

## Play

Press **Play** or <kbd>F5</kbd>. Play saves your changes, checks the project,
compiles the C#, prepares the scenes and starts `SagaRuntime` in the scene
that is open. Press it again, now **Stop**, to end the game.

The arrow beside Play chooses how to play:

| Choice | What starts |
| --- | --- |
| **Play** | One game window. Offline, `OnPlayerJoined` runs once for you. |
| **Server + 2 Players** | A server without a window and two player windows on this computer. |

Play is gray only when there is a real problem, such as no open project or a
broken file. When the game cannot start, the status bar says why in one line
and Problems lists every error with its file and line, such as
`DoorOpener.cs line 7`. Saga opens the C# line, or the block on the Blocks
tab, that needs fixing.

What a behavior writes with `Log.Info` or the **write … in the output** block
goes to the Play log, `SagaRuntime.log`, and to the editor. The **say** block
and `Say` show their words on the game screen and write them there too. A running game that leaves
something out (a missing sound, a screen it cannot read) keeps playing and
reports it in Problems.

## Saga Check

Saga Check builds the project exactly as Play does, plays it headless for a
moment and stops. What stopped Play shows as errors; what the game left out
while playing shows as warnings.

- **Play > Check Game** runs it on demand and puts the findings in Problems.
- A moment after **Save All**, Saga runs it by itself in the background,
  without taking the keyboard away. Play takes over from a check that is
  still running. When a later check comes back clean, the status bar says the
  earlier problems are fixed.

### From the command line

`SagaCheck` sits beside `Saga` in the `bin` folder:

```sh
SagaCheck MyGame/MyGame.sagaproj
SagaCheck MyGame/MyGame.sagaproj --json report.json --play-seconds 10
```

| Exit code | Meaning |
| --- | --- |
| `0` | The game plays and leaves nothing out. |
| `3` | It plays but leaves something out. |
| `1` | Play stops. |

### Checking a computer

`SagaCheck --setup` checks the machine instead of a game. It does what a new
creator does first, where they would do it, and stops at the first step that
fails:

1. Names with letters such as ü or İ in folder names work in Saga.
2. The installed tools are all there.
3. The projects folder (`Documents/Saga Projects`, or `--projects-folder`)
   can be written to. A OneDrive folder is noted.
4. A new project is created and opened there.
5. It plays headless for a moment.

Each failed step says what to do. The test project is deleted afterwards
unless you pass `--keep`, and `--quick` stops before creating one. `--json`
writes the report for other tools. Exit code `0` means a new project opens
and plays on this computer.

## Play options for testing

`SagaRuntime` takes a few options that are handy while testing a build. Run
`SagaRuntime --help` for the full list.

| Option | What it does |
| --- | --- |
| `--headless` | Run without a window or renderer. |
| `--net-server <port>` | Host a multiplayer game on this UDP port. |
| `--net-join <address or code>` | Join a game by address or join code. |
| `--player-name <name>` | The name other players see. |
| `--record-net <file>` | Record this server or client to a file. |
| `--replay-net <file>` | Inspect such a recording offline. |
| `--net-cost` | Write what each object and behavior sends, once a second. |
| `--quality <level>` | Graphics quality: `auto`, `low`, `medium`, `high` or `ultra`. |

## When a game crashes

If Saga or a game you played closes unexpectedly, it saves a crash report
and tells you about it the next time Saga opens, with a button that opens the
reports folder (`%LOCALAPPDATA%\Saga\Crashes` on Windows). Attach the report
when you file an issue from **Feedback**.
