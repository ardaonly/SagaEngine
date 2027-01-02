# Game logic

Most small games need the same few things: something that happens on a
clock, behaviors that tell each other what happened, a score the whole game
can read, and a way to know that two objects touch. Each is one block, and
each block is one line of ordinary C# on the behavior. This page lists them
with the C# they write.

## Clocks, messages and game numbers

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
        if (Shared.AtLeast("score", 5)) Say("You win!");
    }
}
```

Clocks count the behavior's own game time, so they repeat the same way on
every run. A behavior receives the messages sent after it was created, each
one once: those sent earlier in the same frame, and the rest on its next
frame. Shared values and messages belong to one running game and are not
saved. Messages stay on the machine that sent them. The objects these blocks name are found
by their scene id, written as text in the code.

## Showing things on the game screen

The **say** block, `Say("You win!")` in C#, shows its words in the middle of
the game screen for three seconds; a second number, `Say("Go!", 1)`, says how
long. A new message takes the place of the one shown. The words also go to
the Play log. **write … in the output**, `Log.Info` in C#, only writes to the
log: it is for you, not for the player.

The Kit's **Screen** object, in Library > Gameplay > Rules, shows them. Saga
adds it the first time a Kit part or a say block needs it, and Kit parts that
keep a game number show it in the top left corner as they go into the scene:
coins (Coin, Big Star, Coin Goal...), lives (Lives), time (Round Timer) and
keys (Key). Its script, `GameScreen.cs`, has a line for each number; the Kit
adds them under the line that shows what the game says.

A round ends when it is won or lost: the Kit's Goal Flag, Coin Goal, Lives and
Round Timer call `EndRound()`, and from then on lava, spikes and enemies leave
the players alone until the scene starts again. `IsRoundOver` says whether it
has ended.

### The UI package

Add the **UI** package in Packages for more on the screen without making a
UI file. Its blocks are in Looks:

| Block | C# | What it does |
| --- | --- | --- |
| show "Go!" on screen for 2 seconds | `Ui.Message("Go!", 2);` | Big words in the middle, like say. |
| show the title "Level 1" | `Ui.ShowTitle("Level 1");` | Big words near the top until **hide the title**. |
| show the subtitle "Find the key" | `Ui.ShowSubtitle("Find the key");` | Smaller words under the title. |
| show "Ready" at the top left | `Ui.ShowTopLeft("Ready");` | A line in a corner; pick which one on the block. |
| show "Coins" 5 at the top right | `Ui.ShowValueTopRight("Coins", 5);` | "Coins: 5" in a corner. |
| show the bar "Health" at 80 percent | `Ui.ShowBar("Health", 80);` | A bar that fills; three bars at most. |
| show the button "Jump" | `Ui.ShowButton("Jump");` | A button for a control; clicking it presses the control. |
| open the menu "Paused" | `Ui.OpenMenu("Paused");` | Dims the game behind a card; buttons sit on it. |
| if the menu is open | `if (Ui.IsMenuOpen()) { }` | Whether the menu shows. |
| start a countdown from 30 seconds | `Ui.StartCountdown(30);` | Counts down at the top; at zero every behavior receives "countdown over". |
| "Guard" says "Halt!" | `Ui.Talk("Guard", "Halt!");` | Adds a line to the talk box at the bottom. |
| go to the next line | `Ui.NextLine();` | Shows the next line; after the last, every behavior receives "talk over". |
| clear the screen | `Ui.Clear();` | Takes all of the above away. |

**set the title color to** and **set the title size to … percent** style the
title, the subtitle, the corner lines or the bars; pick which on the block.
The screen has six colors, white, yellow, red, green, blue and black, and a
chosen color becomes the closest of them. A size up to 85 percent is small,
from 115 large.

A button shows a control of the project, so "when Jump is pressed" runs
when it is clicked. The controls need a button by that name with a key; the
button shows the key too, such as "Space: Jump". The screen has room for
four buttons. The talk box moves on with **go to the next line**, so put it
under "when Use is pressed", or in the button's own "when … is pressed".

The first time a behavior uses these blocks, Saga adds the Screen object if
the scene has none, puts the UI package's screen in the project's screen
file and adds `Ui.ShowHere();` to `GameScreen.cs`: that line draws what the
blocks asked for, and Saga writes the controls of the buttons into it. When
the project's own bars read another object than the Screen, the package's
bars are drawn with the font instead, because Play reads every bar from one
object.

What the blocks show is for the screen of the machine they run on. On the
server, the blocks that end in **to** a player, such as `Ui.MessageTo("Your
turn", player)`, `Ui.ShowTitleTo`, `Ui.ShowBarTo` and `Ui.ClearFor`, show
on that player's screen alone, and **say on every screen** in the
Multiplayer package reaches everyone.

### Your own screens

The UI package's low level, `Screens` in C#, is for screens you make
yourself: RmlUi documents named in `Content/UI/runtime.ui.json`, each shown
while a key has the value `"shown"`, with texts and bars bound to other keys
of the same object. Its blocks write those keys:

| Block | C# |
| --- | --- |
| show the screen "pause.shown" | `Screens.Show("pause.shown");` |
| hide the screen "pause.shown" | `Screens.Hide("pause.shown");` |
| if the screen "pause.shown" is shown | `if (Screens.IsShown("pause.shown")) { }` |
| set the screen text "hud.name" to "Ada" | `Screens.SetText("hud.name", "Ada");` |
| set the screen number "hud.time" to 12 | `Screens.SetNumber("hud.time", 12);` |
| fill the screen bar "hud.energy" to 40 percent | `Screens.Fill("hud.energy", 40);` |

Each key is written in quotes, as in the screen file, so Saga knows before
Play which keys the behavior writes. A button bound in the screen file
presses its control, which "when … is pressed" hears.

## Game numbers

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
Game, the first time a number is made; it has no shape and its GameRules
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

**Library > Templates > Race for Two** is a whole game for several players made
this way. Its Racer goes in the Player Template, so every player who joins
races their own copy from one of the two player starts, and the Race Finish
keeps the clock in the game number `race.time` and counts the racers home in
`race.finished`, the same for everyone; the first one home wins. Racer and
Race Finish are also parts of their own, under Players and Checkpoints and
goals. Kit parts made for one player look for the object with the scene id
`player`, which a game with several players does not have.

## Touching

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
`Self.IsTouching(other)` asks about any object.

## Clicking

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

A headless server has no mouse, so there OnClick never runs.

## Copies

For a copy with its own clone start event, a formation of images or an
echo of the last few seconds in an offline game, see [Clone](clone.md).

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

## Going to another scene

A game with several scenes, such as a menu and levels, moves between them
with one block:

| Block | C# | What it does |
| --- | --- | --- |
| go to scene "Level2" | `World.LoadScene("Level2");` | Switches the game to that scene of the project. |
| start this scene again | `World.RestartScene();` | Starts the scene that is running from the beginning, as after a game over. Game numbers go back to what they were when the scene began. |
| go to scene "House" and arrive at "Front Door" | `World.LoadScene("House", "Front Door");` | Switches scenes and tells the next one which door the game came in by. |
| start at the door I came in by | `ArriveAtEntry();` | Moves this object to the object the last scene named, such as the house's front door. |

The name is the scene file's name without its ending, the scene id
(`level-2.scene`), or the name you gave the scene when you made it, with any
letter case and spaces (`Level 2`). A Scene Door from the Kit leads to the
project's other scene when it is placed. The switch happens when the frame's update is done, so the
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

Shared values stay, so a score goes along from level to level. Starting the
same scene again is a new try: the game numbers go back to what they were
when the scene began, so the coins of the last try are gone. Numbers whose
name starts with `best`, such as `best.time`, stay. Everything
that belongs to an object, such as its place and its behaviors' fields and
state, starts over. A screen tied to objects of one scene is shown only in
the scenes that have those objects.

When the project has no scene with that name, the game keeps running and the
log says which scenes there are; in C#, `World.LoadScene` returns `false`.

In multiplayer only the server switches, and every player follows and gets
the new scene's world; players who join later start in that scene. A player's
own `World.LoadScene` is ignored with a line in the log. `OnPlayerJoined` runs
again in the new scene for each player, so spawning characters there works as
in the first one. A `--record-net` recording covers one scene and is saved
when the game leaves it.

## Physics

An object with a **Body** and a **Collider** falls, bounces and can be
pushed. The physics blocks speak in meters and seconds, whatever the object
weighs:

| Block | C# | What it does |
| --- | --- | --- |
| jump 1 meters high | `Physics.Jump(1);` | Jumps when standing on something; in the air it does nothing. |
| push toward "door" with strength 2 | `Physics.PushTowards("door", 2);` | Adds that much speed toward the object. |
| explode here with radius 5 and strength 8 | `Physics.Explode(5, 8);` | Throws every body nearby away from this object. |
| if on the ground | `if (Physics.IsOnGround()) { }` | Whether the object stands on something. |
| use gravity off | `Physics.UseGravity(false);` | Lets the object float where it is pushed. |
| freeze me | `Physics.Freeze();` | Stops it where it is until `Physics.Unfreeze()`. |
| launch up with strength 6 | `Physics.Launch(6);` | Throws it upward, in the air too. |
| push forward with strength 4 | `Physics.PushForward(4);` | Adds speed the way it faces; the same block pushes back, left or right. |
| push away from "enemy" with strength 3 | `Physics.PushAwayFrom("enemy", 3);` | Adds that much speed away from the object. |
| pull bodies within 6 meters toward me with strength 4 | `Physics.Pull(6, 4);` | Draws every body nearby toward this object, like a magnet. |
| spin at 90 degrees a second | `Physics.Spin(90);` | Sets it turning around its up axis; 0 stops the turn. |
| stop moving | `Physics.Stop();` | Takes away all speed and spin; it can still fall. |
| slow down by 10 percent | `Physics.SlowDown(10);` | Takes that share of its speed away; each frame, it brakes smoothly. |
| fall with 50 percent gravity | `Physics.SetGravity(50);` | 100 is normal, 50 falls slowly, 0 floats. |
| if moving faster than 3 | `if (Physics.IsFasterThan(3)) { }` | Whether it moves faster than that, in meters per second. |
| if falling | `if (Physics.IsFalling()) { }` | Whether it goes down through the air. |
| if standing still | `if (Physics.IsStill()) { }` | Whether it barely moves. |
| if frozen | `if (Physics.IsFrozen()) { }` | Whether `Physics.Freeze()` holds it. |

An object without a Body has nothing for these blocks to move. The first time
one runs on such an object, the console says so and names the command.

In C#, `Self.Velocity`, `Self.AddForce` and `Self.AddImpulse` give exact
control, and `World.Raycast` finds what a ray hits. A 2D scene runs the same
calls on its 2D physics.

## Walking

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
whether it hit the ground, a wall or a ceiling.

## Looking with the mouse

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

## Sounds

Saga comes with ten short sounds of its own: `saga.coin`, `saga.jump`,
`saga.hurt`, `saga.win`, `saga.lose`, `saga.click`, `saga.pop`, `saga.key`,
`saga.step` and `saga.whoosh`, and a tune that plays round and round,
`saga.music`, which the Kit's Background Music plays. The Kit's coins, players, hazards, doors and
goals play them, and the **play the sound** block (`PlaySound("saga.coin");`
in C#) plays any of them. The first Kit part or block that plays one copies
them into `Content/Audio/Saga` and lists their bank in the project file.

To use a sound of your own, drop a `.wav`, `.ogg`, `.flac` or `.mp3` file on
the scene, or pick it with **Import** above the scene. Saga copies it into
`Content/Audio`, names it after the file, so `Door Creak.wav` plays as
`door-creak`, and adds it to the project's `sounds.bank.json`. Then use the
name in the block or in `PlaySound("door-creak");`.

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
| `PlaySound("saga.coin");` | Plays the sound for the player, from no place: the **play the sound** block. |
| `Self.PlaySound("door.open");` | Plays the event from this object. A spatial sound follows the object while it plays. |
| `var rain = Sound.Play("rain");` | Plays the event without a place, for music and the player's own sounds. |
| `Sound.Stop(rain);` | Stops a sound that is playing. |
| `Sound.IsPlaying(rain)` | Whether it still plays. |

Play and the exported game check every bank when the game starts and carry
the clips along. The listener is the main camera, so sounds pan as the camera
turns. A misspelled event plays nothing and the log names it once; the game
goes on. Without speakers, or with `--headless`, the game runs silent and
`PlaySound` returns 0.

For music that fades over, volumes and sounds heard from nearby, add the
[Audio package](audio.md).

## Sprite animations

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

The first three also play the animations of a 3D character; the
[Animation](animation.md) package has more for those.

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

## Detect, math and lists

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
