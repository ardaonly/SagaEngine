# The Kit

The Kit is the panel on the left of Saga Studio. It holds everything you can
put in a scene: ready-made parts that come with their own C#, whole game
templates, Saga Assets, models and pictures, and the parts you saved
yourself.

## Tabs

| Tab | What is in it |
| --- | --- |
| **Library** | Saga's ready-made parts and Saga Assets, sorted into Gameplay, Basics, Models, Characters and Images. |
| **Recent** | What you added lately, in every project. |
| **My Kit** | Parts you saved, available in every project. |
| **In this project** | What the open scene uses from the Kit, with how many copies, and the models the project keeps. |
| **Tiles** | Tiles and terrains for painting a 2D level. Shown in 2D scenes. |
| **Canvas** | Your drawings and models from [Saga Canvas](canvas.md). |

The Library opens on a first page with your favorites, what you used lately
and shelves such as "Start a game" and "Build an obstacle course". Search
looks through every category. **Filter** keeps parts with a behavior, parts
that fit the open 2D or 3D scene, your favorites or one theme. **Sort**
orders by name or by recent use. Right-click a card to add it to your
favorites.

## Adding a part

- **Double-click** a card to put the part where the scene view looks.
- **Drag** a card into the scene: its marker follows the pointer and the part
  stands where you let go.
- Hold <kbd>Alt</kbd> when you drop on an object to give that object the
  model's look or the part's behavior instead of adding a new one.
  Right-click a card to do the same with the selected object, or to add a
  part without its behavior.
- Press <kbd>/</kbd> anywhere outside a text box, type a name and press
  <kbd>Enter</kbd>.

Choosing a card opens a preview you can drag to turn, with what the part
does, its C# files and **Place**. The first page also suggests what goes with
the part you added last (a Key for a Locked Door, a Teleport Exit for a
Teleporter) and what the scene still lacks, such as a player, a checkpoint
near dangers or a way to win.

## Ready-made parts

Each part brings the C# that runs it, which you can open and change like any
other behavior. Parts add the controls they read to the project's input map,
such as <kbd>Space</kbd> to jump or the mouse to look around.

| Group | Parts |
| --- | --- |
| Players | Player, Jumping Player, First Person Player, Side-Scroller Player, 2D Platformer Player, Top-Down 2D Player, Racer |
| Pickups | Coin, Big Star, Respawning Coin, Extra Life, Key, Speed Boost, Shield, Extra Time, Mystery Gift, Treasure Chest |
| Doors and switches | Door, Locked Door, Switch, Pressure Plate, Switch Door, Coin Gate, Teleporter, Teleport Exit, Elevator, Scene Door |
| Dangers | Lava, Chaser, Spike Trap, Spinning Bar, Patrolling Enemy, Laser Gate, Crusher, Fall Zone |
| Platforms | Moving Platform, Falling, Blinking and Orbiting platforms, Conveyor Belt, Jump Pad, Speed Pad |
| Rules | Game, Title Screen, Background Music, Checkpoint, Goal Flag, Spawn Point, Finish Line, Race Finish, Round Timer, Coin Goal, Lives, Restart Key |
| Scenery | Baseplate, Solid Block, Spinning Cube, Floating Cube, Day and Night, Flickering Lamp |

Parts work together through shared values: a Key opens a Locked Door, a
Shield keeps every danger off, and a Round Timer counts down what Extra Time
adds. Lava and the Chaser send the player back to the last checkpoint it
reached. In a 3D scene the parts wear Saga Assets models (the Coin is a star
coin, the Player is Ace); in a 2D scene they wear the same things' pictures.
Coins, players, dangers, doors and goals play Saga's own sounds, which come
into the project with the first part that plays one.

A Scene Door leads to the project's other scene when it is placed. A Title
Screen goes in a scene of its own: it shows the game's name until the player
presses <kbd>Space</kbd>, then goes to the scene where the game begins, so
make its scene the start scene. Background Music plays Saga's music, or a
sound file you dropped into the scene, and goes on into the next scene.

Most single-player parts look for the object whose scene id is `player`. A
multiplayer game gives each player their own character instead, so use the
parts made for it, such as the Racer and the Race Finish, and keep shared
rules in the **Game** object, whose rules run on the server.

## Templates

**Templates** holds whole games to start from: Obstacle Course, Coin
Collector, Survival Arena, Race Track, Side-Scrolling Level, First Person
Maze and Race for Two. Each arrives as one object holding its parts, so it
moves and undoes as one, and brings the C# it runs.

## My Kit

Select an object and press **Save selected to My Kit**. A saved part keeps a
picture of itself and carries what it needs in another project: its C#, the
models it wears with their textures, and the controls its C# reads.

Right-click a saved part to rename it, describe it, file it in a folder,
update it from the selected object while keeping the earlier version, go back
to an earlier version, share it as one `.sagapart` file or delete it (with
**Bring it back** right after). **Import** adds a `.sagapart` someone shared.

## In this project

**In this project** lists each Kit part the open scene uses, with how many
copies there are. Double-click a part to select every copy. Right-click to
replace them all with the part last chosen in the Library, in one step to
undo. Copies of a My Kit part show when there is a newer version and update
to it in one step. Models no object wears any more can be taken out of the
project.

See [Models and pictures](models-and-pictures.md) for bringing in your own
files.
