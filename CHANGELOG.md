# Changelog

All notable changes to Saga Engine are recorded here, newest first.
The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/)
and versions follow `MAJOR.MINOR.PATCH` from the root `VERSION` file.
See [release guide](SagaWiki/library/engine/releasing.md) for how a release is cut.

Write each entry for someone using Saga, not for the code: what changed for
them, in one line. Group entries under Added, Changed, Fixed or Removed.

## [Unreleased]

### Added

- In offline games the Clone package makes live copies, flying formations and echoes of past moves in C# and Visual Blocks.
- The HTTP package lets games post scores, track replies by name and transfer Save files in C# and Visual Blocks. C# can also set headers, retry requests and cache replies.
- A GLB with an animated character comes into a 3D scene with its animations. The Animation package plays them from C# and Visual Blocks, changes softly between them and knows when one has ended.
- Blocks that ask for an animation show each of a character's animations on the character itself.
- With the player's permission, Webcam shows a live preview and lets games react to light and movement on either side of the image.
- The Windows package opens up to three extra desktop views of the same scene, each with its own camera, size and position.
- Blocks list the names they ask for: scenes, sounds, objects and sprite
  animations. Listen to a sound, see the object marked in the scene or watch the
  animation before you pick it. A name the project does not have turns red, with
  the one you most likely meant one click away.
- The Math package gives C# easing curves, smooth noise, random numbers from a seed and smooth paths through points. Other packages can build on it.
- A built-in package can build on another one. Adding it brings the other package too, and the package page says which package it came with.
- The Subscene package plays another scene inside the running one, with its
  own objects, physics, speed and game numbers, and steers it from outside
  with messages and numbers. It is not drawn and makes no sound yet.
- Every built-in package shows a pixel picture of itself at work on its card in the Packages panel, in the light and the dark theme.
- The UI package draws titles, corner lines and bars in six colors and three sizes, fills real bars, counts down, shows a talk box and shows a message, title or bar on one player's screen. Screens shows, hides and fills screens you make yourself.
- With the player's permission, the Microphone package lets objects react to a clap or play back the player's last words at a different pitch.
- Slow down, speed up or freeze a scene with the Time package. A pause event keeps menus responsive in C# and Visual Blocks.
- The Graphics package changes the sky, fog, light, colors and focus of a 3D
  scene while the game runs, gives single places a look of their own, and lets a
  settings menu change quality, render scale, vertical sync and full screen.
  Single objects can glow, turn to metal or shine without changing others that
  share their material, and lamps can cast shadows. Objects give off fire, smoke
  and sparks, and shots and steps leave marks that fade away. Rooms get
  reflections and bounced light of their own.
- The Audio package fades from one music to the next and keeps it on from
  scene to scene, sets the music, effects and speech volumes, and plays sounds
  that are heard only from nearby. Music gets quieter while speech plays.
- Move, turn, scale and fade objects with Tween in C# and Visual Blocks. C# can also animate numbers.
- Build inventories, dialogue and level data as JSON objects and arrays in C# and Visual Blocks with the JSON package.
- Save & Load keeps progress in slots with autosave and backup recovery. You can also write named text, binary and JSON files.
- The Camera package follows an object, stands behind it or looks through its
  eyes, and shakes, zooms and looks at things, with a block for each. A third
  person camera comes closer when a wall is in the way. It also keeps two
  players or a boss on the screen together, and stays inside bounds.
- Games have sound. Saga comes with ten short sounds of its own, such as
  saga.coin and saga.win, which the Kit's coins, players, hazards, doors and
  goals play, and a play the sound block plays any of them. Drop a .wav,
  .ogg, .flac or .mp3 file on the scene, or pick one with Import, to add your
  own sound; it plays by its file's name.
- A Title Screen part shows the game's name until the player presses Space,
  then goes to the scene where the game begins, and a Background Music part
  plays Saga's tune, or your own, on from scene to scene.
- In a 2D scene, Kit parts such as the Coin, Chaser, Round Timer and Coin Goal
  wear their own pictures in place of grey blocks.
- The say block shows its words in the middle of the game screen, and Kit
  parts show the coins, lives, time and keys they keep in its corner, on a
  Screen object Saga adds by itself. The block that only writes to the log is
  now called write … in the output.

### Changed

- A number in a block is typed in its box, as large or small as you like. The
  panel with a slider or a dial no longer opens over the blocks, and its switch
  is gone from Customize Editor.
- Package cards have square corners and no shadow, like the rest of the editor.
- Starting the same scene again, with R, after a game over or when time is
  up, is a new try: the coins and other game numbers go back to how the scene
  began, and numbers whose name starts with best stay. Winning or losing ends
  the round, so lava, spikes and enemies leave the player alone until then.
- When a script names an object, input or value in a way Saga can't check
  before the game starts, the problem points at the line and says what to
  write there, such as the object's id in quotes. The same goes for a
  [SagaSetting] field or a [SagaAction] method that is written the wrong way.

### Fixed

- A Scene Door finds the scene by the name it was made with, so "Level 2"
  leads to Level2, and a door placed in a project with another scene leads
  there from the start.
- The ground of a new 3D project is solid, so a Jumping Player or any other
  walking character stands on it instead of falling through.
- A new project's file is named after the project, so "Space Run" is saved as
  SpaceRun.sagaproj and not under the name of the template it started from.

### Removed

- C++ headers that no part of Saga used: an early render subsystem with its
  culling and streaming plans, the old script binding loader, the pool
  allocator and the variable-length numbers.

## [0.1.0] - 2026-12-30

**Pre-Alpha 1** is an early build for trying the editor and sharing feedback.
Work on a copy of your project. Project formats and scripting APIs may change.

### Try it

- On Windows x64, run `SagaSetup-0.1.0.exe` or extract
  `Saga-0.1.0-windows-x64.zip` and open `bin/Saga.exe` inside the folder.
- On Linux x64, extract `SAGA-linux-x64-v0.1.0.tar.gz`, enter the extracted
  folder and run `./bin/Saga`.
- Open **Learn** and try **Coin Rush Arena** with a second local player.
  Use **Feedback** in the editor to [report a problem](https://github.com/ardaonly/SagaEngine/issues).

### Highlights

- Drag parts from the Kit into a scene. Link switches to a door, track each
  player's progress or start with one of six game templates.
- Edit a behavior in Visual Blocks or C# and follow the changes in the same file.
- Set the startup scene, window size and game identity in Project Settings.
- Connect 2D bodies with hinges, springs, ropes, sliders, wheels and welds.

### Known issues

An [earlier Linux test run](https://github.com/ardaonly/SagaEngine/actions/runs/52532323201)
reported an editor crash and failures in save and reopen checks, 2D joints,
and sample preparation for RetroRaid and the Kit. Some fixes have landed
since then. We have yet to confirm every case on this build.

<details>
<summary>Full list of changes since 0.0.11</summary>

### Added

- AI Connection, in the View menu, lets Claude Code, Codex or another MCP
  coding agent on your computer work in the open project: read the scenes,
  add objects, parts, components and C# scripts, and start Play. It is off
  until you turn it on, answers this computer only, never reaches Saga's own
  files, and Undo takes back each change.
- Project Settings, in the File menu and the project button, keeps what
  belongs to the whole game in one place: its name, window title, version,
  studio and icon; the screen it is made for, with its shape and size, black
  bars or a picture that fills the window, and whether it starts in a window
  or fullscreen; and the scene an exported game starts in. Play and exported
  games open their window the way the project says.
- Start a guided first game from an empty project list. Learn also creates a
  local two-player Coin Rush Arena. Both examples include an in-editor guide.
- Preview builds show a one-time backup reminder and links to known issues
  and feedback. Home and the editor show the preview number.
- Open Feedback from Home or the editor to draft a GitHub issue, suggest
  a feature or copy the version and system details you choose to share.
- Check this computer at first launch or from Settings to see what needs
  attention before you start a project.
- Connect 2D bodies with hinges, ropes, springs, sliders, wheels and welds.
- Friends can join with a join code. An exported server asks your router to
  forward its port (UPnP) and shows a short code, like `K7Q2-9XMB`; friends
  type it in `Join` instead of an address. The code is your public address
  written short, so it needs no account or service. When the router does not
  allow it, the server says why and the address still works. Set
  `open-port=no` in `server-settings.txt` on a rented server.
- The Kit's Library: Saga's ready-made parts and the Saga Assets in one
  list, sorted into Gameplay, Basics, Models, Characters and Images with
  their subcategories. It opens on a first page with your favorites, what you
  used lately and shelves such as "Start a game" and "Build an obstacle
  course". Search looks through every category; Filter keeps parts with a
  behavior, what fits the open 2D or 3D scene, your favorites or one theme;
  Sort orders by name or by recent use. Right-click a card to add it to your
  favorites. The Recent tab lists what you added lately, in every project.
- Kit cards show the part in 3D, as a picture drawn from the part itself:
  ready-made parts, your saved parts and their objects. Choosing a card
  opens a preview you can drag to turn, with what the part does, its C#
  files and Place. Parts you save to My Kit keep their picture.
- Ready-made parts wear Saga Assets models in a 3D scene: Coin is the Star
  coin, Door a wooden door, Player is Ace, Chaser the Mini Bot, Jump Pad a
  spring, Speed Pad a plate, Checkpoint a map pin, Goal Flag a flag and
  Moving Platform a grass platform. A 2D scene keeps their shapes.
- Drag a Kit card into the scene: its mark follows the pointer and the part
  or model stands where you let go. Models can be placed by pointing too.
  Hold Alt while you click or drop on an object to give that object the
  model's look or the part's behavior instead; right-click a card for the
  same with the selected object, or to add a part without its behavior. A
  double-click puts the part where the scene view looks.
- About forty more ready-made parts in the Kit's Library, each with C# you
  can change: Jumping, First Person and Side-Scroller players; Big Star,
  Extra Life, Key, Speed Boost, Shield, Extra Time, Mystery Gift,
  Respawning Coin and Treasure Chest; Locked Door, Switch, Pressure Plate,
  Switch Door, Coin Gate, Teleporter and Elevator; Spike Trap, Spinning Bar,
  Patrolling Enemy, Laser Gate, Crusher and Fall Zone; Falling, Blinking and
  Orbiting platforms and a Conveyor Belt; Spawn Point and Finish Line;
  Round Timer, Coin Goal, Lives and Restart Key; Day and Night and a
  Flickering Lamp; a solid Baseplate and Solid Block. They work together
  through shared values: a Key opens a Locked Door, a Shield keeps every
  danger off, a Round Timer counts down what Extra Time adds.
- Six whole games to start from under **Templates**: Obstacle Course, Coin
  Collector, Survival Arena, Race Track, Side-Scrolling Level and First
  Person Maze. Each arrives as one object holding its parts, so it moves and
  undoes as one, and brings the C# it runs.
- Parts add the controls they read to the project: Space to jump, the mouse
  to look around, R to start again, beside W A S D.
- A scene takes colliders, physics bodies, trigger zones and lamps however
  old it is: it moves up to the scene format that has them when one is
  first added, as it already did for tiles.
- My Kit carries what a saved part needs in another project: its C#, the
  project models it wears (textures included) and the controls its C#
  reads. Adding it elsewhere brings them along. Right-click a saved part to
  rename it, describe it or file it in a folder (folders show as headings),
  to update it from the selected object while keeping the earlier version,
  to go back to an earlier version, to share it as one .sagapart file or to
  delete it, with **Bring it back** right after. **Import** adds a
  .sagapart someone shared.
- The Kit's **In this project** tab lists what the open scene uses from the
  Kit, each part with its number of copies, and the models the project
  keeps with how many objects wear them. Double-click a part to select every
  copy; right-click to replace them all with the part last chosen in the
  Library, as one step to undo. Copies of a My Kit part show when it has a
  newer version and update to it in one step. A model nothing wears can be
  taken out of the project.
- Press **/** anywhere in the editor but a text box to add a part by name:
  type, then Enter puts the first match where the scene view looks. With
  nothing typed it lists what goes with the scene. The Library's first page
  also suggests what works with the part added last (a Key for a Locked
  Door, a Teleport Exit for a Teleporter) and what the scene lacks for its
  parts (a player, a checkpoint near dangers, solid ground for a jumping
  player, a way to win).
- Several scenes in one project. **+ Scene** above your objects (or File >
  New 2D Scene / New 3D Scene) names and adds a scene and opens it, and the
  scene picker beside it switches between them. Play starts in the scene you
  have open; an exported game starts in the start scene, which + Scene > Set
  as Start Scene picks and the picker marks "(start)".
- A behavior can switch the game to another scene: the "go to scene" block or
  `World.LoadScene("Level2")`. Shared values such as a score come along. In
  multiplayer everyone switches together.
- 2D games: add a 2D scene with **+ Scene** or File > New 2D Scene. Its camera
  is orthographic and looks straight at the scene, the view shows it flat from
  the front, dragging pans and the wheel zooms. Played games use the same flat
  camera.

- The Kit: a panel of cards next to your objects with a search box and three
  tabs. Saga has ready-made parts (Coin, Door, Player and more); double-click
  one to add it to the scene with its behavior. Assets has Saga Assets, 127
  characters, props, buildings and backgrounds with 3D models and 2D looks;
  double-click one to copy it into your project's `Content/SagaAssets`
  folder. My Kit keeps parts you save with "Save selected to My Kit", in
  every project.
- About 75 new blocks in three new categories, Detect, Math and Lists, and
  in Motion, Looks, Control and Game: step forward, slide to a point, face a
  direction, grow, opacity, light color, if not / and / or, comparisons,
  random numbers, rounding, text, list variables and more. Each block is one line of C#,
  and C# written by hand in the same shape shows as the same block.
- Six more ready-made parts, so a small game needs no code: Checkpoint,
  Goal Flag, Lava, Chaser, Jump Pad and Speed Pad. Lava and the Chaser send
  the player back to the last checkpoint it reached.
- Saga Assets ship with Saga. Saga's own art is CC BY 4.0 (credit "Saga
  Assets by Arda Koyuncu"); the Kenney and KayKit pieces are CC0. Each copied
  asset brings an `asset.json` with its credit.
- One object can run several C# scripts. Inspector > Add Component >
  New Behavior... stays available after the first one, each script gets its
  own section titled with its name, and Remove takes away only that script.

- When Saga or a game you played closes unexpectedly, it saves a crash
  report and tells you about it the next time Saga opens, with a button
  that opens the reports folder (`%LOCALAPPDATA%\Saga\Crashes` on Windows).

- Learn page: "Your first game", a seven-step guide (create, play, change
  the scene, add a behavior, build it with blocks, play again, share) with a
  button that creates the First game project.
- **File > Export Game…** checks the project before building a game, a
  server or a client. Pick a Development or Release profile and try the
  exported build from the editor.
- Share the whole export folder or ZIP. On Windows, open the game's
  `.exe`. On Linux, launch `run`. Keep the `Data` folder beside the launcher.
  Players can run the game without installing Saga.
- Play is one button: press it to play, press it again (now Stop) to stop.
- When Play or Export stops on an error, Saga opens the C# line (or the block
  on the Blocks tab) that needs fixing. Double-click any problem in Problems
  to go to its line.

- Code box Blocks tab: behaviors appear as event blocks (When the game starts,
  Every frame, ...) built from the C# file. Change a value, add a block from the
  palette, drag, delete or add an event, and the editor writes the matching C#
  as one undoable edit. The former constants view is now the Values tab.
- Blocks cover most C#: if and if/else (with an else arm), repeat, while, for
  each, stop, local variables, set, change and add 1 to, and any method call.
  A value box takes any C# value, such as `speed * deltaTime`, not only a
  number. C# with no block of its own still shows its code in a block, so
  nothing is hidden.
- Blocks show the behavior's variables: change a starting value, delete a
  variable or make a new one (number, text or true or false).
- The Blocks tab follows the Visual Blocks design in each of its three looks
  (Swiss label, Code line, Soft puzzle): category chips filter the palette,
  C-shaped blocks have an arm and a foot, and the C# the blocks are shows
  underneath. Click a block to see its lines, or a line to find its block.
  With a block selected, palette blocks go right after it (or inside it).
- "Move ... each second" and "turn ... degrees each second" blocks: they
  multiply by `Time.Delta`, so a block in Every frame moves at the same speed
  at any frame rate. A plain "turn by 0 90 0" there turned a cube a quarter
  turn every frame, which looks like it does not move at all.
- What a behavior says (`Log.Info`, the say block) now reaches the Play log
  (`SagaRuntime.log`); before, Play dropped it.
- Opening the Blocks tab gives a short docked Code box room to show the
  blocks, and the C# under the blocks can be dragged shut.

- The new home screen shows template cards and recent projects, with
  Projects, Learn and Settings in the sidebar.
- New project window: name, location (default `Documents\Saga Projects`) and
  template in one step, with the problem shown before you create.
- The editor bundles its fonts (Inter, JetBrains Mono), so it looks the
  same on every machine.
- Saga has its own logo and application icon, and its own icon set: tools
  in one color, objects in the hierarchy colored by kind (camera, light,
  part, script, spawn point).
- Empty project template: a ground, a light, a camera and a player start.
- Unsaved changes show as a dot in the window title, and closing asks
  "Save changes?" with Save, Don't save and Cancel.
- If Saga closes before you save, it offers your unsaved changes back the
  next time you open the project.
- Saga remembers where the camera was in each project.
- A project with no scripts, input map or UI plays: the Empty template can
  press Play right after it is created.
- Hierarchy: right-click to create, duplicate (Ctrl+D), delete (Delete) or
  move an object to the top level, and drag to change its parent. Each edit
  can be undone.
- Inspector edits position, rotation in degrees and scale, one value at a
  time.
- The selected object has move (W), rotate (E) and scale (R) handles in the
  viewport. Hold Ctrl to snap to the grid, press Esc to cancel; a drag is one
  undo step.
- Add menu in the Hierarchy: Cube, Plane, Camera and Light. Cube and Plane
  come with the engine, so a project needs no asset file for them.
- Add or remove a component (Shape, Camera, Light) in Properties and edit
  its values with number boxes, checkboxes and text fields. Turn on
  technical details to see IDs and other technical fields.
- Simpler C# for behaviors: write `Self.Position += Vector3.Up * Time.Delta`,
  `Self.Rotate(0, 90, 0)`, `Self.Color = Color.Gold` or `Self.Visible = false`
  directly in a behavior, with `Time`, `Input`, `World`, `Random` and `Log`
  ready to use. Rotations are in degrees, and `Random` repeats the same
  numbers for the same object every time the game runs.
- Behaviors can find objects by id (`World.Find`), spawn new ones
  (`World.Spawn`) and remove them (`Destroy()`).
- Systems for many objects: a `SagaSystem` runs once per frame, and
  `World.Query<Coin>()` reads and writes the positions of every object with
  the `Coin` behavior in one step. Moving 1,000 objects this way is about
  twice as fast as each object moving itself.
- Inspector: Add Component > New Behavior... asks for a name, creates
  `Scripts/<Name>.cs`, attaches it to the selected object and opens it in
  the Code box. The permissions it needs come from the code.

### Changed

- A new project is **3D** or **2D**, chosen on Home and in New Project, in
  place of First game and Empty. Sagox is in its first scene: the 3D model in
  a 3D game and its picture as a sprite in a 2D game. The tutorial on the
  Learn page still makes its First game arena.

- Saga Studio now has one default layout. The Kit sits on the left, Objects
  and Properties sit on the right, and the Code Box opens below the scene.
- Changing the project file without changing its packages (adding a scene,
  say) no longer stops Play: Saga writes the package lock again by itself.

- C# API: the object type behind `Self` and `World.Find` is now `GameObject`
  (was `ScriptEntity`), so compiler messages name it plainly. The unused
  `Self.Transform` facade (`SelfFacade`, `TransformFacade`, `Vector3Value`) is
  removed; use `Self.Position`.

- New flat light and dark editor theme. By default Saga follows the system's
  light or dark setting and falls back to light when it cannot tell.
- Panel titles, the toolbar and Play follow the new style; Play is the one
  primary button.
- A behavior no longer needs `[SagaBehaviorModule("...")]`: Saga names it
  after its class (`Coin`, `DoorController`). The attribute stays for a
  behavior that must keep its name when the class is renamed. Converting an
  old scene changes only the scene, not your C# files.
- C# behaviors run faster: all behaviors update in one call per frame, and
  the everyday script API (transform, state, input, configuration) is
  cheaper per call and no longer creates garbage for the C# garbage
  collector.
- Play saves unsaved changes first. When the game cannot start, the status
  bar says why in one line and Problems lists every error with its file and
  line, such as `DoorOpener.cs line 7`. C# errors are in English and no
  longer repeat the file name in the message.

### Removed

- The old C++ block model (block definitions, stacks, snap rules, block IR and
  lowering in VisualBlocksEditor). Blocks are now only a view of the C# file.

- The Light, Dark, Midnight, Nord and Solarized Dark themes. A saved choice
  moves to the new light or dark theme.
- Arena Rush is no longer a new-project template and is not installed. It
  stays in the repository under `Samples/ArenaRush`.
- The switch that turned the open scene between 2D and 3D (the **2D**
  button over the scene and View > 2D Scene). A scene is made 2D or 3D and
  stays so: add one of the other kind with **+ Scene** or File > New 2D Scene
  / New 3D Scene. The bar over the scene says which kind is open.

### Fixed

- Recovery copies catch up after rapid edits to scenes, scripts, input maps
  and project settings. Saga warns if a copy cannot be written.
- Choose Not now to keep recovery copies until you edit those files. Skipping
  a save on another file leaves them alone. Recovery checks for external
  changes before applying or discarding the offered copy.
- Opening an unsupported project format now explains which version is needed
  before checking project references.

- A project without a `SagaPackage.lock`, such as an Empty Project saved by
  an earlier Saga, gets one when it opens and can be played again.
- Turning off a package module that could not be checked now says why the
  check failed instead of "Module usage inputs changed."
- The editor could crash when it closed right after a change to the scene.
- Uninstalling Saga on Windows also removes its empty `.sagaproj` file type
  entry.
- The mouse wheel now zooms orthographic views (Front, Top, Side) instead
  of doing nothing.

- Play no longer turns grey when the project has unsaved changes. Play
  saves first, so only real problems (packages not ready, a broken file)
  keep it off.
- Opening a project made with an earlier Saga build updates its
  `SagaPackage.lock` for this build, so Play works again without running the
  packager by hand. A lock that is wrong for another reason is left alone.
- The Code view now colors C# the same way as the C# beside the blocks in
  Split, and uses a monospace font.
- Problems no longer says "Layout and shortcut changes are off because
  Saga's editor setup did not load" on every start.
- A number typed with a decimal, such as 0.1, showed in its block as
  0.10000000149011612.
- The category chips above the block palette wrap onto a second row in a
  narrow Code Box instead of running off its edge.

- New Behavior works on a part you just added. Making the C# file refreshed
  the object list, which dropped the selection, so Saga said "This object
  already runs ..." and left the new script unattached.
- Saga no longer crashes a few seconds after opening or creating a project.
  Code problems reported while your scripts were being checked could change
  the Problems list from the wrong thread and corrupt it.
- Error messages from Windows, dotnet and the C# compiler are in English on
  every Windows display language. Before, a Turkish Windows showed them in
  Turkish, often with broken letters.

- The installed Saga on Windows no longer mistakes itself for a source
  checkout. Before, packages failed to load (Package.Lock.GraphMismatch) and
  Play stayed greyed out.
- Pressing a key no script listens to (W, A, S or D in Arena Rush, which
  reads movement with `Input.IsHeld`) no longer closes the game.
- When the game itself reports an error, Play now says what it was instead
  of "SagaRuntime returned a valid structured failure result".
- On Windows, Play from the editor now finds `SagaRuntime.exe` and starts the
  game window instead of reporting the runtime as unavailable or crashing.
- Stopping an ordinary Play session no longer reports it as failed.
- Flat ground planes face up, so the Empty template's ground shows in the
  editor and in the game.
- Rotations read back as the same angles they were set with.
- Objects show their material color and are lit by the scene's light; before,
  every shape drew plain white. The selected object shows highlighted.
- Each side of a box is shaded on its own, so boxes no longer blend into the
  ground.
- The Empty template's light is softer, so the ground no longer looks white.
- C# script tests start on Windows: the .NET runtime is found as
  `dotnet.exe` and its paths use Windows separators.

</details>

## [0.0.11] - 2026-12-05

### Added

- Windows is the primary development platform: `scripts\build.ps1` and
  `scripts\test.ps1` build and test with MSVC 14.38, Conan and CMake.
- `Saga --version` prints the build version. Development builds show
  `X.Y.Z-dev+<commit>`; builds of a release tag show `X.Y.Z`.
- Release workflow: pushing a `vX.Y.Z` tag that matches `VERSION` builds the
  Windows and Linux packages and publishes them as a GitHub Release.
- Windows installer (`SagaSetup-X.Y.Z.exe`) and portable zip, built by
  `scripts\package.ps1`: per-user install without administrator rights, Start
  menu entry, optional desktop shortcut, `.sagaproj` file association and an
  uninstaller. Nothing else needs to be installed to run Saga.

### Changed

- The NixOS environment (`shell.nix`) is used only by the Linux CI lane;
  Linux is a secondary platform built with plain Conan and CMake.
- The build version is read from a generated header instead of compile
  definitions, so a new commit no longer rebuilds the whole engine.

### Fixed

- MSVC build errors in the editor, renderer and test code.
- Saga opens projects, runs Play and builds on Windows: it finds its tools and
  the runtime, package locks match the ones made on Linux, deep project folders
  no longer exceed the 260 character path limit, and non-ASCII text in scripts
  is no longer corrupted.
- A project that cannot be opened now shows why instead of failing silently.
