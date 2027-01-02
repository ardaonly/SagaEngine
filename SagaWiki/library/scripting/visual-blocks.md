# Visual Blocks

Visual Blocks are another way to read and edit a C# behavior. They are not a
second language and not a second program: every block is one line of C#, and
the C# file is the only thing that is saved and run. Change a block and Saga
writes the C#; write C# by hand in the same shape and it shows as the same
block.

## Where the blocks are

Open a behavior and choose the **Blocks** tab of the Code Box. Each behavior
shows its variables and its events, each event as a stack:

- `OnStart` reads **When the game starts**, `OnUpdate` reads **Forever**,
  `OnTouch` reads **When I touch something**, and so on for every event in
  [Behaviors in C#](behaviors.md#events).
- Each method of the behavior shows as its own stack, called by name.
- A method marked `[SagaAction("Jump")]` reads **When Jump happens**.

Under the blocks the C# is shown in the same colors. Click a block to
highlight its lines, or click a line to select its block. Drag the C# strip
shut if you only want the blocks.

## Editing with blocks

Everything you do with a block is one C# edit and one step to undo:

- Change a value in a block's box. A box takes any C# value, such as
  `speed * deltaTime`, and offers the variables it can read while you type.
- Pick a name from its list. A box that names a scene, a sound, an object or
  an animation has a <kbd>▾</kbd> beside it, described below.
- Add a block from the palette. With nothing selected it goes to the end of
  the first event; with a block selected it goes right after it, or inside it.
- Drag, delete, duplicate (<kbd>Ctrl</kbd> <kbd>D</kbd>), copy and paste
  blocks. The clipboard holds C#, so C# copied from anywhere pastes as blocks.
- Put a block inside a new **if** or **repeat**, or take a container's blocks
  out.
- Move blocks into a new function. Values they read from their event, such as
  `deltaTime`, become the function's parameters.
- Rename a variable everywhere it is used in the file.
- Write a note on a block. It is saved as the `//` lines right above the
  statement.

Saga only applies an edit when the file has not changed since it was
planned and the result still compiles, so a block edit cannot break the
behavior.

A block let go on empty canvas starts a stack of its own, marked "Not run: no
event on top". It is kept as comment lines at the end of the class, so the
game builds without it. Drag it under an event to make it run.

### Names and their lists

The <kbd>▾</kbd> beside a box lists what the project has, with a search:

| The box names | The list offers | Before you pick |
|---|---|---|
| a scene | the project's scenes | |
| a sound | your sounds and Saga's own | the play button beside a sound plays it |
| an object | the open scene's objects, by the name you gave them | corners mark the object in the scene |
| an animation | the animations of the selected object or the character below it, or every one in the scene when there is none | the animation plays in the list |

Names can still be typed, and in C# they stay plain text. A name the project
does not have turns red, with the one you most likely meant beside it: click
**Level2?** to write it. An object is looked for by its scene id, so
"Player" is marked when the scene has `player`. A script can also make
objects while the game runs, so a name that is like no object in the project
is left as it is.

Blocks from packages get the same lists. A text parameter called `scene`,
`sound`, `music`, `target`, `character`, `ghost` or `clip` is one of these names.

To give another object the same blocks, drag an event's top block onto that
object in Objects. The blocks are added to the same event in the first script
that object runs.

## The palette

The palette groups blocks by what they do: Events, Control, Motion, Looks,
Sensing, Operators, Game, Variables and Lists. Category chips show one group
at a time, and the search box keeps the blocks whose words, description or C#
contain what you type.

One job has one block. Blocks that do the same thing in slightly different
ways are one block with a word to pick: "when Jump is pressed" becomes held
or released, "move … once" becomes each second, "rounded off" becomes down or
up. Picking another word keeps the values in their boxes, and each word still
writes its own C#.

Value blocks fill a box with a known value, such as "my height position"
(`Self.Position.Y`), "distance to Player" (`DistanceTo("Player")`) or "Jump
is pressed" (`Input.IsPressed("Jump")`). Drag one onto a box, or right-click
the box and choose **Use a value block**.

**Make a variable** adds a number, a text, a yes or no, or a list. A variable
"for every player" is a number the whole game shares; see
[Game logic](game-logic.md#game-numbers).

## High and low blocks, and three looks

The block level decides what a block says. **High** and **Mixed** show every
block as a sentence (`Move forward 2 meters`); **Low** shows each one as its
line of C# (`Self.Position += Self.Forward * 2;`) and names each stack by its
method. The level is yours to choose for each kind of work; it never changes
the code.

The **Look** only changes how blocks are drawn:

| Look | How it looks |
| --- | --- |
| **Swiss label** | White blocks, thin lines and a small category square. The default in the light theme. |
| **Code line** | Each block colored like a line of code. The default in the dark theme. |
| **Soft puzzle** | Rounded blocks with a light category fill and a puzzle tab. |

The canvas moves like a sheet of paper: drag its empty part or use the middle
button to move the view, <kbd>Shift</kbd> and the wheel to scroll sideways,
and <kbd>Ctrl</kbd> and the wheel, or `-`, `100%` and `+` under the canvas,
to zoom.

## C# with no block

C# that has no block of its own still shows its code in a block, so nothing is
hidden and nothing is lost. `if` and `if`/`else`, `repeat`, `while`, `for`,
`foreach`, `break`, `continue`, local variables, assignments and any method
call all have blocks.

## Blocks from your own code and packages

Every public method that returns nothing and that a behavior can call is a
block, with no attribute needed: a method of a behavior base class, of a
member such as `Self` or `Log`, or of a public static class, in the project or
in a package. Its words come from its name and parameters, and its tooltip
from its documentation comment:

```csharp
/// <summary>Turns the object to face a point in the world.</summary>
public void LookAt(float x, float y, float z) { ... }   // "look at x 0 y 0 z 5"
```

`[SagaBlock]` is there for when the defaults are not enough:

```csharp
[SagaBlock("show {value} on the screen as {key}", Category = "Variables",
    Level = BlockLevel.Low, Code = "Context.State.TrySetInt32({key}, {value});")]
public bool TrySetInt32(string key, int value) { ... }
```

The label names each parameter in braces, in whatever order reads best.
`Code` gives the exact statement when the call cannot be written from the
behavior's members, and `Level = BlockLevel.Low` marks a block that exposes
the exact engine call. `Family` and `Choice` merge the methods of a class
into one block with a word to pick, and `Hidden = true` keeps a method out
of the palette. A `[SagaBlock]` that cannot become a block is listed with its
reason on the Blocks tab, never dropped silently.

Blocks from a package module that is turned off stay out of the palette.
