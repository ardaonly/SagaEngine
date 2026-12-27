---
title: C# and Visual Blocks
status: current
owner: SagaWiki
reviewed_against: 0.0.11-post-cutover
---

# C# and Visual Blocks

C# source is the behavior source of truth. Visual Blocks are an editor projection and authoring surface over that source. They do not define an independent behavior graph, bytecode format, or second runtime virtual machine.

C# is Saga's only scripting language, behind a language-neutral behavior contract.
A behavior's logical module identity comes from its class name:
`StarterArena.DoorController` becomes
`behavior://project/starter-arena.door-controller`, so creators never write an
identity. Renaming the class renames the behavior, and scenes that use the old name
report a missing behavior until it is attached again. A behavior that must keep its
identity across renames can pin it with `[SagaBehaviorModule("behavior://...")]`;
the C# fully qualified type and project-relative source path remain separate backend
source identities. No additional scripting language or runtime VM is implied.

## High-level and low-level C#

A behavior derives from `SagaBehavior` and reads as plain game code:
`Self.Position += Vector3.Up * Time.Delta`, `Self.Rotate(0, 90, 0)`,
`Self.Color = Color.Gold`, `World.Find("door")`, `World.Spawn("coin")`,
`Self.Destroy()`. Rotations are in degrees, and `Random` repeats the same numbers for
the same object on every run. Failed engine calls become diagnostics instead of
return codes.

A `SagaSystem` is a behavior attached once that works on many objects:
`World.Query<Coin>()` lists every object with the `Coin` behavior in creation
order, and `Positions()` / `SetPositions()` read and write all of their positions
in one engine call. Both levels can be mixed in one file. Capabilities follow the
code: the script tool infers each behavior's capabilities from the members it
uses.

## Creating a behavior in the editor

`+ New script` under the blocks lets one object have many scripts: it gives the selected object another script without asking for a name.
Each script is a new C# file named after the object (`Door Script` makes
`DoorScript.cs`, the next one `DoorScript2.cs`), attached the same way and opened
in the blocks. So two "When the game starts" stacks can live in two files and
never get in each other's way. Above the blocks, `SCRIPTS` lists every script
the selected object runs, the open one marked; clicking another opens it.
The bin beside a script takes it off the object in one undo step; its C#
file stays in `Scripts/`, so it can be added to this or another object again.
To give another object the same blocks, drag an event's top block out of the
canvas and let go on that object in Objects. Its blocks are added at the end
of the same event in the first script that object runs, the event too when
it has none; an object with no script gets a new one named after it. The
stack you dragged stays where it was.

Inspector > Add Component > New Behavior... asks for a name, turns it into a
class name (`door opener` becomes `DoorOpener`; accented letters lose their
accent), writes `Scripts/<Name>.cs` from a short high-level template, attaches it to the
selected object with an empty capability list and opens it in the Code box. A
file that already exists is reused, never overwritten. An object can run
several behaviors, each with its own attachment and section in the Inspector;
the same script twice on one object is refused (the editor, the packager and
the runtime all check this, because the runtime keeps one instance per object
and script). The editor computes the identity with the same rule as the
script tool (`NewBehavior.h` mirrors `BehaviorIdentity.cs` for ASCII names).

Play saves unsaved documents, then analyzes and compiles the project. When that
fails, the status bar names the first problem with its file and line and
Problems lists all of them; C# compiler messages are reported in English.

## Many views, one behavior

Blocks are recomputed from the C# file and have no model or IR of their own. Compiled assemblies and binding manifests belong to the scripting tool/runtime path. Their authority is bounded:

- block values express an authoring projection;
- generated C# is derived when a visual operation produces source;
- compiled assemblies execute validated source inputs;
- binding descriptors connect script and native contracts;
- read-only product descriptors record evidence without becoming source.

No artifact may silently override the C# source it was derived from.

## Block libraries

Blocks come from libraries, not from a fixed list in the editor, and nobody has
to mark a method for it to become one. Besides the built-in palette, every
public method that returns nothing and that a behavior can call is a block: a
method of a behavior base class, of the type of a behavior member (`Self`,
`Log`, a project's own `Audio`) or of a public static class, in the project or
in a referenced package assembly. Its words come from its name and parameters,
and its description from its documentation summary:

```csharp
/// <summary>Turns the object to face a point in the world.</summary>
public void LookAt(float x, float y, float z) { ... }   // "look at x 0 y 0 z 5"
```

The block writes an ordinary call, reached through the behavior's own members
(`Self.LookAt(0, 0, 5);`, `Log.Warn("low");`) or through the type for a static
method. A disabled package's blocks stay out of the palette, and calls the
built-in blocks already show keep their built-in block.

`[SagaBlock]` is optional, for when the defaults are not enough:

```csharp
[SagaBlock("show {~} {value} on the screen as {key}", Category = "Variables", Level = BlockLevel.Low,
    Family = "screen", Choice = "number", Code = "Context.State.TrySetInt32({key}, {value});")]
public bool TrySetInt32(string key, int value) { ... }
```

The label names each parameter in braces, in whatever order reads best.
`Code` gives the exact statement when the call cannot be written from the
behavior's members. `Level = BlockLevel.Low` marks a block that exposes the
exact engine call, so one library can offer everyday blocks and precise ones.
The attribute also offers a method that would not be found on its own, such as
one that returns a value, and `Hidden = true` keeps a method out of the
palette. `Family` and `Choice` make one block for one job: the methods of a
class that share a family show as one block, `{~}` in the label is where its
word goes, and picking a word switches the call, as saving yes or no, a
number or text does here, and as freeze and unfreeze, sleep and wake do in
the physics package. A `[SagaBlock]` that cannot become a block (an unknown parameter in
the label, a `ref` parameter, no way to reach the method) is reported with its
reason in the Blocks tab, never dropped silently.

From the runtime package, `Log.Warn`, `Log.Error`, `LookAt` and `MoveTowards`
are found this way; end the game and giving the screen a value return a
value, so they are offered with `[SagaBlock]`. `TrySetPosition` has no block
of its own: Go to writes the same engine call, just as fast. A behavior that derives from a project base class
(`Player : GameBehavior`) is recognized as a behavior, and the base class's
methods and members work inside it.

## Making a game with blocks

Most small games need the same few things: something that happens on a
clock, behaviors that tell each other what happened, a score the whole game
can read, and a way to know that two objects touch. Each is one block, and
each block is one line of ordinary C# on the behavior:

| Block | C# | What it does |
| --- | --- | --- |
| every 2 seconds | `if (Every(2)) { }` | Runs its blocks once every two seconds of game time. Each place it is written keeps its own clock. |
| once after 3 seconds | `if (After(3)) { }` | Runs its blocks a single time, three seconds after it first ran. |
| broadcast "start" | `Broadcast("start");` | Sends a message to every behavior in the game, this one included. |
| when I receive "start" | `if (Received("start")) { }` | Runs its blocks once for each message with that name. |
| if near "Player" within 1 meters | `if (IsNear("Player", 1)) { }` | Asks whether this object is within that distance of the object with that scene id. |
| chase "Player" at 3 meters each second | `Chase("Player", 3);` | Moves toward the object and stops on arrival; put it in Forever. |
| face "Player" | `Face("Player");` | Turns to look at the object, keeping upright. |
| set game number "score" to 0 | `Shared.Set("score", 0);` | Sets a number every behavior can read. A number never set reads 0. |
| change game number "score" by 1 | `Shared.Change("score", 1);` | Adds to it; a negative amount takes away. |
| if game number "score" is at least 10 | `if (Shared.AtLeast("score", 10)) { }` | Tests it. `Shared.Get("score")` gives the number for any other test. |

A coin that spins, counts itself when the player reaches it, and a ghost that
chases the player and gets faster after each coin:

```csharp
public sealed class Coin : SagaBehavior
{
    public override void OnUpdate(float deltaTime)
    {
        Self.Rotate(0, 90 * deltaTime, 0);
        if (IsNear("Player", 1.5f))
        {
            Shared.Change("score", 1);
            Broadcast("coin taken");
            Self.Destroy();
        }
    }
}

public sealed class Ghost : SagaBehavior
{
    private float speed = 1;

    public override void OnUpdate(float deltaTime)
    {
        Chase("Player", speed);
        Face("Player");
        if (Received("coin taken")) speed += 0.5f;
        if (Shared.AtLeast("score", 5)) Log.Info("You win!");
    }
}
```

Clocks count the behavior's own game time, so they repeat the same way on
every run. A behavior receives the messages sent after it was created, each
one once: those sent earlier in the same frame, and the rest on its next
frame. Shared values and messages belong to one running game and are not
saved. Messages stay on the machine that sent them. The objects these blocks name are found
by their scene id, which must be written as text in the code, so the script
tool can list the objects a behavior reaches and grant it the right to move
toward them.

A game number and a screen value are kept apart. A game number (`Shared`) is
one number for the whole game, which every behavior can read and change. A
screen value (`show … on the screen as …`, `Context.State` in C#) is a yes or
no, a number or a text that belongs to one object; the fields of its screen
that use that name show it, and it goes when the object is removed.

In a game with several players, game numbers are the same for everyone. The
server keeps them and sends each change to every player. A change made on a
player's machine, such as a coin their character picks up, shows there at
once and goes to the server, which passes it on. Two players adding to the
score at the same moment both count, because a change travels as the amount
added.

To make one in the blocks, choose Make a variable, pick "for every player"
and type its name. Only numbers can be shared this way. The number gets its
first value in the Game object: a block "set game number … to 0" in its
"when the game starts". The Kit adds that object, from Library > Gameplay >
Game rules, the first time a number is made; it has no shape and its GameRules
script runs on the server, so a game with many players starts its numbers
once. Each behavior's VARIABLES list shows the game numbers it uses and the
ones the Game object starts, marked "every player".

To watch a number while playing, click the eye beside it in VARIABLES. Its
value then shows in the top left corner of the game, on a values panel that
comes with the engine and has room for eight values. The eye adds a block
"show … on the screen as …" to the behavior's "every frame" (for a game
number, to the Game object's), puts a line for it in the project's screen
file, `Content/UI/runtime.ui.json`, made and named in the project when it
has none, and has the Game object show the panel when the game starts.
Clicking the open eye takes the value off the panel; the block stays.

Library > Templates > Race for Two is a whole game for several players made
this way. Its Racer goes in the Player Template, so every player who joins
races their own copy from one of the two player starts, and the Race Finish
keeps the clock in the game number `race.time` and counts the racers home in
`race.finished`, the same for everyone; the first one home wins. Racer and
Race Finish are also parts of their own, under Players and Checkpoints and
goals. Kit parts made for one player look for the object with the scene id
`player`, which a game with several players does not have.

### Touching

Two objects touch when their colliders overlap or their surfaces meet,
whatever moves them: physics, a script, or nothing at all. A ball resting on
the floor touches it, and so does a trigger the player walks into.

| Block | C# | What it does |
| --- | --- | --- |
| When I touch something | `public override void OnTouch(GameObject other)` | An event: runs once when this object starts touching another, just before Forever. `other` is the object it touched. |
| When I stop touching something | `public override void OnTouchEnd(GameObject other)` | Runs once when they stop touching. |
| if the touched object is "Coin" | `if (other.Is("Coin")) { }` | Inside a touch event, asks which object was touched. |
| remove the touched object | `other.Destroy();` | Inside a touch event, removes the object that was touched. |
| if touching "Lava" | `if (IsTouching("Lava")) { }` | Anywhere: asks whether this object touches that one right now. |

A player that collects coins and loses on lava:

```csharp
public sealed class Player : SagaBehavior
{
    public override void OnTouch(GameObject other)
    {
        if (other.Is("Coin"))
        {
            Shared.Change("score", 1);
            other.Destroy();
        }
    }

    public override void OnUpdate(float deltaTime)
    {
        if (IsTouching("Lava")) Broadcast("lost");
    }
}
```

Only objects with a Collider touch anything, and only root objects, as with
physics. `Self.Touching()` lists every object touching this one, and
`Self.IsTouching(other)` asks about any object. A behavior that uses touches
needs the physics capability, which the script tool grants on its own.

### Clicking

A click is the left mouse button going down over an object in the game. The
runtime follows a ray from the camera through the cursor and gives the click
to the nearest object with a Collider, a trigger included, so a wall in front
hides what is behind it. While a script has locked the cursor for mouse look,
the middle of the view aims instead, which suits a crosshair. A click on a
button of the game's screen stays with the screen and reaches no object.

| Block | C# | What it does |
| --- | --- | --- |
| When I am clicked | `public override void OnClick()` | An event: runs once per click on this object, just before Forever. |
| the clicked object | `Input.Clicked()` | Anywhere: the object clicked this frame, or an invalid one when there was no click. Lets one behavior, such as the game's rules, handle clicks on many objects. |

A button in the world that opens a door, and a game rule that scores a click
on the target:

```csharp
public sealed class DoorButton : SagaBehavior
{
    public override void OnClick()
    {
        World.Find("Door").TrySetActive(false);
    }
}

public sealed class TargetRules : SagaBehavior
{
    public override void OnUpdate(float deltaTime)
    {
        var clicked = Input.Clicked();
        if (clicked.Is("Target"))
        {
            Shared.Change("hits", 1);
            clicked.Destroy();
        }
    }
}
```

A behavior that reacts to clicks needs the input capability, which the script
tool grants on its own. A headless server has no mouse, so there OnClick never runs.

### Copies

A game often needs many of one thing: coins, enemies, bullets. Make one in
the scene, hide it, and copy it while playing:

| Block | C# | What it does |
| --- | --- | --- |
| make a copy of "Coin" | `Copy("Coin");` | Copies the object and its children, with their look, collider, body and behavior, and shows the copy where the original is. |
| make a copy of "Coin" at 0 1 0 | `CopyAt("Coin", 0, 1, 0);` | The same, and puts the copy at that place. |

The copy's behavior is the original's and starts on its own before the next
frame: its "When the game starts" runs for each copy. `Copy` returns the new
object, so C# can go on with it: `var coin = Copy("Coin"); coin.Color = Color.Red;`.
`World.Clone("Coin")` and `Self.Clone()` make an exact copy, hidden if the
original is hidden. When an object is removed, its behavior stops: "When
removed" runs once and nothing else of it runs again. An object that was
removed is not found any more, so blocks that name it (if near, chase, if
touching) just do nothing.

### Going to another scene

A game with several scenes, such as a menu and levels, moves between them
with one block:

| Block | C# | What it does |
| --- | --- | --- |
| go to scene "Level2" | `World.LoadScene("Level2");` | Switches the game to that scene of the project. |
| start this scene again | `World.RestartScene();` | Starts the scene that is running from the beginning, as after a game over. |
| go to scene "House" and arrive at "Front Door" | `World.LoadScene("House", "Front Door");` | Switches scenes and tells the next one which door the game came in by. |
| start at the door I came in by | `ArriveAtEntry();` | Moves this object to the object the last scene named, such as the house's front door. |

The name is the scene file's name without its ending, or the scene id
(`level-2.scene`). The switch happens when the frame's update is done, so the
rest of the code still runs in the old scene. Then "When I am removed" runs for
every behavior, the old scene's objects go away, and the new scene starts from
the beginning. Naming the scene that is running starts it again, and "start
this scene again" does that without naming it, so the same behavior works in
every level.

A door between scenes names where the game arrives: `World.LoadScene("House",
"Front Door")` goes into the house, and the player's "start at the door I came
in by" puts it where the object called Front Door stands. The entry is a name
or a scene id; `World.SceneEntry` reads it, and it is empty when the game
started in the scene or came without one. This is how a side-view level and a
3D room lead into each other: the room's door goes back with
`World.LoadScene("Level1", "House Door")` and the player comes out at the
level's house door. Restarting the scene keeps the entry.

A scene can fade: a Scene fade on any of its objects turns the screen to a
color over its fade out as the game leaves the scene, and clears it over the
fade in as the game arrives. The game holds still while the screen darkens.
When the next scene has no fade of its own, the last scene's fade in is used.
A multiplayer game changes scenes at once, as the server tells it to.

Shared values stay, so a score goes along from level to level. Everything
that belongs to an object, such as its place and its behaviors' fields and
state, starts over. A project interface tied to objects of one scene is shown
only in the scenes that have those objects.

When the project has no scene with that name, the game keeps running and the
log says which scenes there are; in C#, `World.LoadScene` returns `false`.

In multiplayer only the server switches, and every player follows and gets
the new scene's world; players who join later start in that scene. A player's
own `World.LoadScene` is ignored with a line in the log. `OnPlayerJoined` runs
again in the new scene for each player, so spawning characters there works as
in the first one. A `--record-net` recording covers one scene and is saved
when the game leaves it.

### Walking

"move" puts an object somewhere even if a wall is in the way. A player or an
enemy should walk instead:

| Block | C# | What it does |
| --- | --- | --- |
| walk with the move keys at 5 and jump 1.2 | `WalkWithInput(5, 1.2f);` | Walks with the `Move` input at 5 meters each second (up is forward), jumps 1.2 meters when `Jump` is pressed on the ground, and falls when nothing holds it up. |
| walk 0 -2 meters each second | `Walk(0, -2);` | Walks along the ground at that speed, with gravity. |

Put either block in "Forever". Walls stop a walking object and it slides
along them, it climbs gentle slopes and small steps, stops at steep ones and
stays on the ground going down; triggers do not stop it. It uses the
object's own collider (a capsule fits a character best), or a person-sized
capsule when it has none, and only a root object walks. In C#,
`IsOnGround` says whether it stands on something, `Gravity` sets how fast it
falls, `WalkWithInput(6, jumpAction: "Hop")` takes other input names, and
`Self.Walk(x, y, z)` moves by an amount and returns where it ended up and
whether it hit the ground, a wall or a ceiling. Walking needs the physics
capability, and the input it reads, which the script tool grants on its own.

### Looking with the mouse

A game seen through the player's eyes turns with the mouse. In the input map,
an `Axis2D` action can read how far the mouse moved:

```json
{ "actionId": "Look", "valueType": "Axis2D",
  "bindings": [{ "device": "Mouse", "control": "Motion", "displayName": "Mouse" }] }
```

`Input.Vector("Look")` is then the distance the mouse moved since the last
frame, in pixels, with up positive. It is zero when the mouse stays still, so
turning by it needs no `deltaTime`. `"processor": { "invertY": true }` turns the
up and down direction around. An `Axis1D` action can read the wheel the same
way with `"control": "Wheel"`.

`Input.LockCursor()` hides the pointer and keeps it in the window while the
window has focus, and `Input.LockCursor(false)` gives it back. The pointer comes
back by itself when the window loses focus or the game stops, and locks again
when the window gets focus back. `Input.IsCursorLocked()` says whether a
script asked for the lock. [Input maps](input-maps.md) lists every control an
action can read.

### Sounds

A project lists its sound banks under `audioBanks` in the project file:

```json
"audioBanks": [{ "id": "my-game.sounds", "kind": "audio-bank", "path": "Content/Audio/game.bank.json" }]
```

A bank names sound events and the clips each one plays (`.wav`, `.ogg`,
`.flac` or `.mp3`, next to the bank or below it). An event with
`"spatial": true` sounds from where its object is and gets quieter with
distance; `"loop": true` repeats it until it is stopped:

```json
{ "version": 1, "events": {
    "door.open": { "clips": ["door-open.wav"], "gain": 0.8, "spatial": true, "minDistance": 2, "maxDistance": 30 },
    "rain": { "clips": ["rain.ogg"], "loop": true } } }
```

| C# | What it does |
| --- | --- |
| `Self.PlaySound("door.open");` | Plays the event from this object. A spatial sound follows the object while it plays. |
| `var rain = Sound.Play("rain");` | Plays the event without a place, for music and the player's own sounds. |
| `Sound.Stop(rain);` | Stops a sound that is playing. |
| `Sound.IsPlaying(rain)` | Whether it still plays. |

Play and the exported game check every bank when the game starts and carry
the clips along. The listener is the main camera, so sounds pan as the camera
turns. A misspelled event plays nothing and the log names it once; the game
goes on. Without speakers, or with `--headless`, the game runs silent and
`PlaySound` returns 0. Playing sounds needs the `World.Audio.Play`
capability, which the script tool grants on its own.

### Sprite animations

A sprite with an Animation plays its clips by itself: with "Follows
movement" on it shows "idle", "run", "jump" and "fall" as the object moves.
A behavior can play a clip of its own on top, such as an attack, and wait
for a moment in it:

| Block | C# | What it does |
| --- | --- | --- |
| play animation "attack" | `Self.PlayAnimation("attack");` | Plays the clip. One that does not loop plays once, then the animation chooses again; one that loops plays until it is stopped. |
| let the animation choose its clip again | `Self.StopAnimation();` | Hands the choice back to the animation. |
| if animation "attack" is playing | `if (Self.IsPlayingAnimation("attack"))` | Whether that clip shows now. |
| when the animation reaches "hit" | `if (Self.AnimationEvent("hit"))` | Runs once each time the animation shows a frame marked "hit". |

`Self.PlayAnimation("dance", 2)` plays a clip twice as fast, and
`Self.AnimationFrame` says which frame shows, from 1. Playing the clip that
already plays changes only its speed, so the block can sit in "Every frame".
A clip marks its moments in the scene file, on frames counted from 1:

```json
{ "name": "attack", "frames": ["hero-attack-1", "hero-attack-2", "hero-attack-3"],
  "framesPerSecond": 12, "loop": false, "events": [{ "frame": 2, "name": "hit" }] }
```

An Animation "Seen from" `"TopDown"` is for a world seen from above: it
shows "walk-up", "walk-down" and "walk-side" by the way the object walks,
and "idle-up", "idle-down" and "idle-side" by the way it last faced, with
"walk", "run" and "idle" for the clips it doesn't have. Animations play
where the game is drawn; a server without a window, or another player's
machine in a multiplayer game, shows the clips its own animations choose.
They need the `World.Appearance.ReadWrite` capability, which the script tool
grants on its own.

### Detect, math and lists

Three more categories cover what a game asks and works out. A block in them
writes one line of C#, and any line with the same shape reads back as that
block, whoever wrote it:

| Category | Some of its blocks | C# |
| --- | --- | --- |
| Detect | if "Coin" is in the game; set score to the distance to "Player"; set score to the game time | `if (World.Find("Coin").Exists) { }`, `score = DistanceTo("Player");`, `score = Time.Elapsed;` |
| Math | set score to a random number from 1 to 10; set score to 2.5 rounded off; with a 50 percent chance | `score = Random.Range(1, 10);`, `score = MathF.Round(2.5f);`, `if (Random.Chance(50 / 100f)) { }` |
| Lists | add 1 to items; set score to item 1 of items; for each item in items | `items.Add(1);`, `score = items[1 - 1];`, `foreach (var item in items) { }` |

Motion, Looks, Control and Game grew too: step forward, slide to a point at a
speed, set my side, height or depth position, face a direction, grow, set
size to a percent, opacity, light brightness and color, if not / and / or, if
a is more than b, and blocks that change another object by its scene id
(show, color, put, remove).

List blocks count from 1 (item 1 is the first), like the letters of a text;
in C# the same list counts from 0, so the block writes `items[1 - 1]`. Add a
list with Make a variable > list of numbers or list of texts; it is a
`List<float>` or `List<string>` field.

A block is low level only when it gives something its everyday block cannot:
one call for many objects at once (the "faster" version named in a block's
tip) or information the everyday block hides, such as what "if something is
ahead" hit and how far away it is (`hit.Object`, `hit.Distance`).

## Block and node classification

SagaScript owns the block palette, its categories and slots (`BehaviorBlocks.cs`). Script tooling may extract node-library metadata from C# source. Metadata must classify a node honestly as runtime-backed, projection-only, or unsupported/placeholder according to available evidence. A visible node name or generated `node_metadata.json` does not prove inventory, audio, spawning, scheduling, or any other runtime feature by itself.

## Safe patch application

A source patch must identify the expected file, span, and prior content or hash. Application should reject stale or ambiguous input instead of mutating whatever text currently occupies the range. The review surface should show the proposed semantic change and diagnostics before commit to source.

Editor tooling must not make unannounced source edits in the background. Compile feedback can shorten the loop, but it does not weaken staleness checks or source ownership.

## API levels

High-level scripting contracts are the default authoring surface. Low-level lifecycle, handle, and host interfaces exist for controlled integration. Unsafe or native interop capability should be explicit, narrow, and validated rather than implied by ordinary script access.

## Current surface boundary

The production `Code Box` has three tabs: `C#`, `Blocks` and `Values`.

**Blocks** shows each behavior class as its variables (fields) and its event
methods (`OnStart` reads "When the game starts", `OnUpdate` "Forever" (it runs every frame),
`OnCreate` "When I appear", `OnDestroy` "When I am removed", `OnTouch` "When I
touch something", `OnTouchEnd` "When I stop touching something", `OnClick` "When I
am clicked", a `[SagaAction("Jump")]`
method "When Jump happens", and each of the behavior's own methods as
"Function Name()"). Every statement becomes a block:

- Templates with their own words: move, turn, go to, set size, show/hide, set
  color, set active, remove, spawn, say (`Log.Info`), "when an input is
  pressed/held/released", stop (`return;`).
- Game blocks (see Making a game with blocks below): every N seconds, once
  after N seconds, broadcast and "when I receive", if near an object, chase
  and face an object, set, change or test a shared value such as the
  score, the touch blocks: if touching an object, if the touched object
  is, and remove the touched object, make a copy of an object, here or
  at a place, and walk, with the move keys or at a speed.
- Control: `if` and `if`/`else` (the else is the block's second arm, shown as otherwise),
  `repeat N times` (`for (var i = 0; i < N; i++)`), other `for` loops, `while`,
  `do`, `foreach`, `break` ("stop repeating") and `continue` ("next round").
- Variables: `var name = value;`, set (`x = v;`), change (`x += v;`), reduce
  (`x -= v;`), and add or take 1 (`x++;`, `x--;`).
- A call of one of the behavior's own methods reads in words with one box per
  argument: `Heal(2);` shows as "heal 2", and the palette offers it only inside
  that behavior and the behaviors that derive from it.
- A call of a library method shows that library's block (see Block libraries
  below).
- Any other method call: the method name followed by one box per argument.
- Each second: "move x y z meters each second" and "turn x y z degrees each
  second" write `Self.Move(1 * Time.Delta, 0, 0);` and
  `Self.Rotate(0, 90 * Time.Delta, 0);`, so a behavior moves at the same speed
  at any frame rate. Their boxes show the amount per second; C# written as
  `N * deltaTime` shows as the same block. Picking "once" instead moves or
  turns once each time the block runs, which in "Forever" is every frame.
- In **When Jump is pressed**, type a key such as `W` in place of `Jump`
  or use the arrow beside it. Choose **held** to run every update while
  the key stays down. [Input maps](input-maps.md) lists the supported
  keys and explains how project actions take priority.
- One block for one job: blocks that do the same job in slightly different
  ways are one block, and a word on it picks the way. "when Jump is pressed"
  becomes held or released, "move ... once" becomes each second, "if a is
  more than b" becomes is less than or equals, and so on for and / or,
  change / reduce, rounded off / down / up, sine / cosine, smaller / larger,
  my side / height / depth position, pause / resume the replay, remove
  this object / the touched object / the object, a copy in its place / at a
  point, set active of me / the object (another object by its scene id),
  set size evenly / by axis, grow / multiply size, face / set rotation to,
  and if ... then / then, otherwise. Some blocks have two words to pick, each
  with its own list: "move forward 2 meters once" picks the way (forward /
  back / up / down / right / left) and how often (once / each second); "I go
  to the point" picks who goes (I / the object) and where to (the point / the
  object); "show me" picks show or switch between shown and hidden, and me or
  the object; "set color of me to color Gold" picks me or the object, and a
  color by name or by color code. `TrySetPosition` has no block of its own,
  since Go to makes the same call. The palette shows each of these
  once; searching for any of its ways finds it. Each way still writes its own
  C# (`Input.IsHeld`, `MathF.Floor`, `-=`), and that C# reads back as the
  block with that word picked. Picking another word is one undoable edit:
  the values stay in their boxes, and an if keeps the blocks inside it and
  its otherwise part. Picking "then, otherwise" adds an empty otherwise
  part (`else { }`); picking "then" takes it away only while it is empty.
- Value blocks: a box whose C# is a known value reads as that value, as a
  round block ("my height position" for `Self.Position.Y`, "distance to
  Player" for `DistanceTo("Player")`, "Score rounded down" for
  `MathF.Floor(Score)`), and a condition as a square one ("Jump is pressed"
  for `Input.IsPressed("Jump")`, "I am shown" for `Self.Visible`). A value
  inside it shows in brackets. Choosing the value block opens its C# in the
  box, and editing it edits that C#; a sum or anything else that is not one
  known value keeps showing its C#. A value box's right-click menu has "Use a value
  block", which writes the chosen value block's C# in the box with its
  starting values; a condition box lists the conditions first. The palette
  lists the value blocks under the blocks, and dragging one onto a value box
  does the same. Value blocks
  that differ by one word are one value block too, with that word picked
  from the list beside it: my side / height / depth position, rounded off /
  down / up, the smaller / larger of two values, and an action is pressed /
  held / released. Picking another word keeps the values inside it. A text
  or a number inside a value block is typed in place, as "Player" in
  "distance to Player", and only that value changes in the C#; other C#
  inside it shows in brackets and is edited with the whole box.
- Blocks read as sentences: their first word starts with a capital, as in
  "When Jump is pressed" or "Move up 2 meters"; the C# is not changed.
- Anything else still shows its C# in a block, so nothing is hidden.

A value box holds any C# value: `90 * deltaTime` or `score > 10` can be edited
in place. While typing, the box offers the variables the block can read:
locals declared before it, loop variables, the event's parameters and the
behavior's fields. The language service accepts the new value only when it parses as one
C# expression and the edited file adds no compile error. A `ref` or `out`
argument is read-only. A field's starting value is edited the same way; fields
can also be deleted (when unused) or added (number, text, or true or false).

Every block gesture is a controlled C# edit: change a value, add a block from the
palette (with nothing selected it goes to the end of the first event; with a
block selected it goes right after it, or inside a selected container), drag a
block where you let go, delete, move up or down, duplicate, put a block inside
a new `if` or `repeat`, take a container's blocks out, move a block into a new
function (values it reads from its event, such as `deltaTime`, become the
function's parameters, and a call takes its place), rename a variable (a
private field or a `var` local, everywhere it is used in the file), add a
missing event method, add a new function, copy a block and paste it after
another block or at the end of an event (in this behavior or another one; the
clipboard holds the block's C#, so C# copied from anywhere else pastes as
blocks too), and write a note on a block. A note is the `//` lines right above
the statement, with no blank line between; the block shows it, and it moves,
copies and is deleted with its block. Ctrl+C, Ctrl+V and Ctrl+D copy, paste
and duplicate the selected block. The language service plans the edit, the editor applies it only when
the source is unchanged since the plan and the candidate adds no new compile
error, and the result is one `Edit Blocks` undo step in the C# document. Blocks
are never stored or run on their own; the C# file is the only source.

The canvas moves like a sheet of paper: drag its empty part (or drag with the
middle button) to move the view, use Shift with the wheel to scroll sideways,
and use `-`, `100%` and `+` under the canvas, or Ctrl with the wheel, to draw
the blocks from half their size to half again. There is always empty room
past the last stack, so a stack can be dragged further out. The block list
beside the categories wraps a long sentence onto a second line, and draws a
block that holds blocks, such as `if` or `repeat`, with its open mouth.

Blocks can also wait with no event on top. Let a block go on the empty canvas
and it starts a stack of its own there, marked "Not run: no event on top". Such
a stack is kept in the behavior's own C# file as comment lines at the end of
its class, under a line that marks it, so the file still builds and the game
runs without it:

```csharp
    // Saga: blocks with no event (not run) 1
    // Self.Rotate(0, 90, 0);
```

More blocks can be dropped on the stack, and dragging it, or one of its
blocks, onto an event (or picking Put under on its quiet line) turns the lines
back into C# under that event, where they run. A block that does not run shows
its values but changes them only once it is under an event again, because only
there can the language service check them. Renaming a variable does not reach
these lines, since they are comments.

The palette groups blocks by what they do:
Events, Control, Motion, Looks, Sensing (the `Detect` blocks), Operators (the
`Math` blocks), Game, Variables and Lists. The ids in the JSON stay as they were.

The block level picks what a block says. High and Mixed show every block as
its sentence (`Move forward 2 meters`), Low shows it as its line of C#
(`Self.Position += Self.Forward * 2;`) and names each stack by its method
(`OnUpdate`). The `Look` selector only changes how the same blocks are drawn,
each look with its own fixed colors: Swiss label (white blocks, thin lines, a
small category square, the default in the light editor), Code line (dark, the
default in the dark editor) and Soft puzzle (rounded blocks with a light
category fill and a puzzle tab). So a dark editor at High still reads as
sentences, and a light one at Low as C#.

A sentence never shows C#: a row of numbers says which way each one goes
(`Move right 0 up 1 back 0 meters`, `Tip 0 turn 90 roll 0 degrees`, `back` being
+Z since forward is -Z), a yes or no box reads yes or no, and a block has a
small picture before its words, such as a flag for When the game starts, a
loop for Forever, an arrow for a turn, and the way a move goes. Blocks that
take a `Vector3`, and the console, seed and torque calls, are Low blocks: at
High they wait under More control. Low shows the C# itself, with no pictures. Category chips above the palette
show one category at a time, and the search box above the palette keeps
only the blocks whose words, description or C# contain what is typed. Under the blocks, the C# file is shown with the
same colors: clicking a block highlights its lines, and clicking a line selects
its block.

**Values** lists the constants of the open file and edits one literal at a
time. A constant is a controlled field when it is declared `const` in a
non-generic type, its type is `bool`, `int`, `float`, `double`, or `string`, and
its initializer is one plain literal (an optional leading minus for numbers, a
regular quoted string for text). Other initializers stay read-only. An edit is
refused when the value does not parse for the field type, when the candidate
source introduces a new compile error or a disabled-package reference, or when
the document, span checksum, or package generation changed after planning.

Edits from both tabs share Editor Undo/Redo with typed C# edits and are saved,
compiled, and played like any other source change.

Code Box capability routing is explicit by module language. The C# backend supplies
source editing, diagnostics, navigation, projection, and controlled-edit services.
An unknown or unavailable language produces an unavailable view and never falls back
silently to C#.

The `VisualBlocksEditor` module keeps only the read-only script projection used
by the Values tab. The earlier C++ block model (block definitions, stacks, snap
rules, block IR and lowering) was removed because blocks are a view of C#, not
a second model. Compiler, debugger, graph, node, pin, type-system, evaluation,
and runtime-host surfaces do not exist.

See [C# and Visual Blocks contracts](../reference/csharp-and-visual-blocks-contracts.md) for compatibility categories, projection/graph/IR boundaries, node levels, exact hash/span patching, staleness, compile, and runtime rules.

The separate native/managed execution boundary is documented in [Runtime scripting host and lifecycle](../reference/runtime-scripting-host-and-lifecycle.md).
