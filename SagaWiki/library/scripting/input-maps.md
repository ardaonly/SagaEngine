# Input maps

The project's input map, usually
`Input/Input.saga.json`, gives each action a name and lists the keys, buttons,
sticks and mouse moves that drive it. Scripts then ask about the name, so a
player can rebind a key without anyone changing code.

## Using a key in a block

In **when Jump is pressed**, replace `Jump` with `W` or choose a key from
the arrow beside the field. Pick **pressed** for one update when the key
goes down, **held** for every update while it stays down, or **released**
for one update when it comes up. A block for continuous movement usually
wants **held**. Use an event that runs every frame.

The same rules apply to `Input.IsPressed("W")`, `Input.IsHeld("W")` and
`Input.IsReleased("W")`. An exact project action or interaction name wins.
Otherwise these three button queries accept a keyboard name, ignoring case
and surrounding whitespace. The literal key stays on that key when the player
rebinds an action. A key such as W can move the player and run a block at
the same time. Reading a key adds no entry to the project file.

Supported names include A–Z, 0–9, Space, Enter, Escape, Tab, Backspace,
Up, Down, Left, Right, Shift, Ctrl, Alt, F1–F12, Home, End, Insert, Delete,
PageUp and PageDown. Shift, Ctrl and Alt each accept either side. Use LShift
or RShift for a specific side. For gamepad support or player rebinding,
use a named action such as Jump.

The project file points to the map, and the map's `inputMapId` must match the
id there:

```json
"inputMaps": [{ "id": "my-game.input", "kind": "input-map", "path": "Input/Input.saga.json" }]
```

## A small map

```json
{
  "schemaVersion": 1,
  "inputMapId": "my-game.input",
  "contexts": [
    { "contextId": "Global", "priority": 200, "enabled": true, "exclusive": false }
  ],
  "actions": [
    {
      "actionId": "Jump", "displayName": "Jump", "runtimeRole": "Gameplay", "context": "Global",
      "bindings": [
        { "device": "Keyboard", "control": "Space", "displayName": "Keyboard Space" },
        { "device": "Gamepad", "control": "South", "displayName": "Gamepad South" }
      ]
    },
    {
      "actionId": "Move", "displayName": "Move", "runtimeRole": "Gameplay", "valueType": "Axis2D",
      "bindings": [
        { "device": "Keyboard", "control": "W", "displayName": "Keyboard W", "direction": "PositiveY" },
        { "device": "Keyboard", "control": "S", "displayName": "Keyboard S", "direction": "NegativeY" },
        { "device": "Keyboard", "control": "A", "displayName": "Keyboard A", "direction": "NegativeX" },
        { "device": "Keyboard", "control": "D", "displayName": "Keyboard D", "direction": "PositiveX" },
        { "device": "Gamepad", "control": "LeftStick", "displayName": "Gamepad LeftStick",
          "processor": { "deadZone": 0.16, "saturation": 0.96, "exponent": 1.25 } }
      ]
    },
    {
      "actionId": "Look", "displayName": "Look", "runtimeRole": "Gameplay", "valueType": "Axis2D",
      "bindings": [{ "device": "Mouse", "control": "Motion", "displayName": "Mouse Motion" }]
    }
  ]
}
```

## Actions

| Field | What it holds |
| --- | --- |
| `actionId` | The name scripts use. Each one appears once in the map. |
| `displayName` | The name a player sees, for example on a rebinding screen. |
| `runtimeRole` | `Gameplay` for the game, `UI` for menus and screens. |
| `valueType` | `Button` (the default), `Axis1D` for one number or `Axis2D` for two. |
| `context` | Optional: the context the action belongs to. |
| `consumeInput` | Optional, `true` by default: whether this action takes the key so that a lower context does not see it. |
| `bindings` | The controls that drive the action. An axis needs at least one. |

## Bindings

Every binding has a `device`, a `control` and a `displayName`, which is always
the device and the control with a space between them, such as
`"Keyboard Space"`. A control can drive only one action in each context.

| Device | Button controls | Analog controls |
| --- | --- | --- |
| `Keyboard` | `A` to `Z`, `0` to `9`, `Enter`, `Space`, `Escape`, `Tab`, `Backspace`, `Up`, `Down`, `Left`, `Right` | none |
| `Mouse` | `Left`, `Right`, `Middle`, `X1`, `X2` | `Motion` (Axis2D), `Wheel` (Axis1D) |
| `Gamepad` | `South`, `North`, `East`, `West`, `Start`, `Select`, `LeftBumper`, `RightBumper`, `LeftThumb`, `RightThumb`, `DPadUp`, `DPadDown`, `DPadLeft`, `DPadRight` | `LeftStick`, `RightStick` (Axis2D); `LeftX`, `LeftY`, `RightX`, `RightY`, `LeftTrigger`, `RightTrigger` (Axis1D) |
| `Touch` | `Contact`, `Tap`, `DoubleTap`, `LongPress`, `SwipeLeft`, `SwipeRight`, `SwipeUp`, `SwipeDown` | `Drag`, `Pan` (Axis2D); `Pinch`, `Rotate` (Axis1D) |

A button can also drive an axis. It then needs a `direction`: `PositiveX` or
`NegativeX`, and for an `Axis2D` also `PositiveY` or `NegativeY`. Up is
positive Y. Analog controls take no direction.

An analog binding may have a `processor`:

- `deadZone` (0.15 when left out) ignores small pushes of a stick.
- `saturation` (1) is how far the stick must go to count as fully pushed.
- `exponent` (1, from 0.1 to 8) bends the curve, so small pushes give finer control.
- `invertX`, and on an `Axis2D` also `invertY`, turn a direction around.

Mouse motion and the wheel use only `invertX` and `invertY`. They report how far
the mouse moved or scrolled since the last frame, in pixels, and zero when it
stays still. That is why a script turns by them without `deltaTime`.

## Contexts

A context is a group of actions that can be switched on and off, such as the
game's controls and a pause menu. `priority` decides which context sees a
key first when two want it, and the context declared first wins a tie.
`exclusive: true` hides every context below it while it is active, which suits
a menu over the game. `enabled` says whether it is active when the game starts.
Scripts switch them with `Input.PushContext("Menu")`, `Input.PopContext("Menu")`
and `Input.IsContextActive("Menu")`.

## Taps, holds and combos

`interactions` makes new button actions out of existing buttons. Each one has
its own `actionId`, a `type` and the `inputs` it watches:

| Type | Inputs | Timing | Fires when |
| --- | --- | --- | --- |
| `Tap` | 1 | `durationMs` | the button is let go before `durationMs`. |
| `Hold` | 1 | `durationMs` | the button has been held for `durationMs`. |
| `DoubleTap` | 1 | `durationMs`, `windowMs` | the button is pressed again within `windowMs` of letting it go. |
| `Chord` | 2 to 16 | optional | the buttons are down together. |
| `Combo` | 2 to 16 | `windowMs` | the buttons are pressed in that order, each within `windowMs` of the last. |

```json
"interactions": [
  { "actionId": "Dash", "type": "DoubleTap", "inputs": ["Jump"], "durationMs": 200, "windowMs": 250 }
]
```

Times are whole milliseconds from 1 to 60000.

## Reading actions in C#

| C# | Answers |
| --- | --- |
| `Input.IsPressed("Jump")` | whether it went down this frame. |
| `Input.IsHeld("Jump")` | whether it is down now. |
| `Input.IsReleased("Jump")` | whether it came up this frame. |
| `Input.Value("Throttle")` | how far an `Axis1D` is pushed, usually -1 to 1. |
| `Input.Vector("Move")` | the two numbers of an `Axis2D`. |
| `Input.LockCursor()` | holds and hides the mouse pointer in the window, for looking around with the mouse. |

A misspelled action reads as not pressed and zero.
[Game logic](game-logic.md#looking-with-the-mouse) shows these in use.

## Rebinding

A game can let players remap its controls from C#:

| C# | What it does |
| --- | --- |
| `Input.Rebind("Jump", "keyboard", "Space", "K")` | Moves the Jump binding from Space to K. |
| `Input.BeginRebind("Jump", "keyboard", "Space")` | Waits for the next key the player presses, for a rebinding screen. |
| `Input.ResetBinding("Jump", "keyboard", "Space")` | Puts one binding back. |
| `Input.ResetProfile()` | Puts every binding back. |

Each call returns a status that says whether it worked. The player's choices
are saved per game in their own folder, next to the graphics settings (see
[Graphics and quality](../make/graphics.md#settings-for-players)), so the
project's map stays as you wrote it.
