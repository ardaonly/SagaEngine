// SPDX-License-Identifier: MPL-2.0
// BehaviorBlocks.cs
// Blocks are a view of a behavior's C#: one statement is one block, and
// every block edit is a text edit of that C#. Calls, assignments, local
// variables, if/else, loops and returns all become blocks whose values can be
// edited in place; a value that is not a plain literal is an expression slot
// edited as C# text. Only statements with no block shape (try, switch,
// lambdas...) stay read-only code blocks, which can still be moved or removed.

using System.Globalization;
using System.Text;
using System.Text.Json.Nodes;
using Microsoft.CodeAnalysis;
using Microsoft.CodeAnalysis.CSharp;
using Microsoft.CodeAnalysis.CSharp.Syntax;
using Microsoft.CodeAnalysis.Text;

namespace SagaScript;

internal sealed class BlockEditException(string code, string message) : Exception(message)
{
    public string Code { get; } = code;
}

/// <summary>
/// What a value box holds. Expression is any C# expression typed as text;
/// Variable is the name of a field or local; Name is a new local's name.
/// </summary>
/// Rate is a number per second: the C# multiplies it by Time.Delta, so the
/// block does the same thing at any frame rate.
internal enum BlockSlotKind { Number, Text, Toggle, Color, Expression, Variable, Name, Rate }

internal sealed record BlockSlotTemplate(string Name, BlockSlotKind Kind, string Default);

/// <summary>
/// One palette entry. <see cref="Target"/> is the call or assigned member a
/// statement must start with to show as this block; <see cref="Code"/> is the
/// C# written when the block is added, with {0}, {1}... for the slot values.
/// Generic templates (if, repeat, let...) have no target: every statement of
/// that shape shows as them.
/// </summary>
internal sealed record BlockTemplate(
    string Id, string Category, string Label, string Target, BlockTemplateShape Shape,
    string Code, BlockSlotTemplate[] Slots)
{
    /// <summary>
    /// For each slot, the position of its argument in the call; null when
    /// slots and arguments are in the same order. A [SagaBlock] label may
    /// show a method's parameters in any order.
    /// </summary>
    public int[]? ArgumentOrder { get; init; }

    /// <summary>The assembly a library block comes from, "project" for a behavior's own function, empty for built-in blocks.</summary>
    public string Library { get; init; } = "";

    /// <summary>High for everyday blocks, Low for blocks that trade simplicity for speed or control.</summary>
    public string Level { get; init; } = "High";

    public string Description { get; init; } = "";

    /// <summary>The C# documentation id of the method a library block calls.</summary>
    public string DocumentationId { get; init; } = "";

    /// <summary>The behavior whose function this block calls; it only works inside that behavior.</summary>
    public string OwnerType { get; init; } = "";

    /// <summary>The low-level call that does this block's work for many objects at once, if any.</summary>
    public string Faster { get; init; } = "";

    /// <summary>A library block's family ([SagaBlock] Family, named with its class); empty for none.</summary>
    public string Family { get; init; } = "";

    /// <summary>The word that picks a library block in its family.</summary>
    public string Choice { get; init; } = "";
}

/// <summary>
/// Pattern: the template's own C# is the shape. A statement shows as the
/// block when it has the same syntax as <see cref="BlockTemplate.Code"/>, each
/// {0}, {1}... standing for any value and an empty body for any blocks.
/// </summary>
internal enum BlockTemplateShape { Call, Assign, AssignVector, AssignColor, IfCall, Generic, Pattern }

internal static partial class BehaviorBlocks
{
    public static readonly string[] ColorNames =
        ["White", "Black", "Gray", "Red", "Orange", "Yellow", "Gold", "Green", "Blue", "Purple", "Pink", "Clear"];

    public const string Events = "Events", Control = "Control", Motion = "Motion", Looks = "Looks",
        Game = "Game", Variables = "Variables", Physics = "Physics", Code = "Code",
        Detect = "Detect", MathCategory = "Math", Lists = "Lists";

    private static BlockSlotTemplate Number(string name, string value) => new(name, BlockSlotKind.Number, value);
    private static BlockSlotTemplate Rate(string name, string value) => new(name, BlockSlotKind.Rate, value);
    private static BlockSlotTemplate Text(string name, string value) => new(name, BlockSlotKind.Text, value);
    private static BlockSlotTemplate Toggle(string name) => new(name, BlockSlotKind.Toggle, "true");
    private static BlockSlotTemplate Condition(string value) => new("condition", BlockSlotKind.Expression, value);
    private static BlockSlotTemplate Value(string name, string value) => new(name, BlockSlotKind.Expression, value);
    private static BlockSlotTemplate Variable(string name = "variable") => new(name, BlockSlotKind.Variable, "");
    /// <summary>A list field of the behavior; its default picks the first list.</summary>
    private static BlockSlotTemplate List() => new("list", BlockSlotKind.Variable, ListDefault);
    private static BlockSlotTemplate ColorName(string name, string value) => new(name, BlockSlotKind.Color, value);

    private const string ListDefault = "@list";

    private static BlockTemplate Pattern(string id, string category, string label, string code,
        BlockSlotTemplate[] slots, string level = "High", string description = "") =>
        new(id, category, label, "", BlockTemplateShape.Pattern, code, slots) { Level = level, Description = description };

    public static readonly BlockTemplate[] Palette =
    [
        new("control.if", Control, "if {condition} {~}", "", BlockTemplateShape.Generic,
            "if ({0})\n{{\n}}", [Condition("true")]),
        new("control.if-else", Control, "if {condition} {~}", "", BlockTemplateShape.Generic,
            "if ({0})\n{{\n}}\nelse\n{{\n}}", [Condition("true")]),
        new("control.repeat", Control, "repeat {times} times", "", BlockTemplateShape.Generic,
            "for (var i = 0; i < {0}; i++)\n{{\n}}", [Number("times", "10")]),
        new("control.if-pressed", Control, "when {action} is {~}", "Input.IsPressed", BlockTemplateShape.IfCall,
            "if (Input.IsPressed({0}))\n{{\n}}", [Text("action", "Jump")]),
        new("control.if-held", Control, "when {action} is {~}", "Input.IsHeld", BlockTemplateShape.IfCall,
            "if (Input.IsHeld({0}))\n{{\n}}", [Text("action", "Jump")]),
        new("control.if-released", Control, "when {action} is {~}", "Input.IsReleased", BlockTemplateShape.IfCall,
            "if (Input.IsReleased({0}))\n{{\n}}", [Text("action", "Jump")]),
        // Clocks and messages: each written place keeps its own clock, and
        // each message reaches every behavior once.
        new("control.every", Control, "every {seconds} seconds", "Every", BlockTemplateShape.IfCall,
            "if (Every({0}))\n{{\n}}", [Number("seconds", "1")]),
        new("control.after", Control, "once after {seconds} seconds", "After", BlockTemplateShape.IfCall,
            "if (After({0}))\n{{\n}}", [Number("seconds", "3")]),
        new("control.received", Control, "when I receive {message}", "Received", BlockTemplateShape.IfCall,
            "if (Received({0}))\n{{\n}}", [Text("message", "start")]),
        new("control.if-near", Control, "if near {target} within {meters} meters", "IsNear", BlockTemplateShape.IfCall,
            "if (IsNear({0}, {1}))\n{{\n}}", [Text("target", "Player"), Number("meters", "1")]),
        new("control.award-nearest", Control,
            "increase {name} by {amount} for the nearest player within {meters} meters, then",
            "TryAwardNearestPlayer", BlockTemplateShape.IfCall,
            "if (TryAwardNearestPlayer({0}, {1}, {2}))\n{{\n}}",
            [Text("name", "coins"), Number("amount", "1"), Number("meters", "1")]),
        new("control.if-touching", Control, "if touching {target}", "IsTouching", BlockTemplateShape.IfCall,
            "if (IsTouching({0}))\n{{\n}}", [Text("target", "Coin")]),
        // "other" is what the touch events name the object they touched.
        new("control.if-touched", Control, "if the touched object is {target}", "other.Is",
            BlockTemplateShape.IfCall, "if (other.Is({0}))\n{{\n}}", [Text("target", "Coin")]),
        new("control.stop", Control, "stop", "", BlockTemplateShape.Generic, "return;", []),
        // Only valid inside a loop; the compile check refuses them anywhere else.
        new("control.break", Control, "stop repeating", "", BlockTemplateShape.Generic, "break;", []),
        new("control.continue", Control, "next round", "", BlockTemplateShape.Generic, "continue;", []),
        // Every frame wants these two: they move and turn by an amount each
        // second instead of each frame.
        new("motion.glide", Motion, "move right {x} up {y} back {z} meters {~}", "Self.Move", BlockTemplateShape.Call,
            "Self.Move({0}, {1}, {2});", [Rate("x", "1"), Rate("y", "0"), Rate("z", "0")]),
        new("motion.spin", Motion, "tip {x} turn {y} roll {z} degrees {~}", "Self.Rotate", BlockTemplateShape.Call,
            "Self.Rotate({0}, {1}, {2});", [Rate("x", "0"), Rate("y", "90"), Rate("z", "0")]),
        new("motion.move", Motion, "move right {x} up {y} back {z} meters {~}", "Self.Move", BlockTemplateShape.Call,
            "Self.Move({0}, {1}, {2});", [Number("x", "0"), Number("y", "1"), Number("z", "0")]),
        new("motion.rotate", Motion, "tip {x} turn {y} roll {z} degrees {~}", "Self.Rotate", BlockTemplateShape.Call,
            "Self.Rotate({0}, {1}, {2});", [Number("x", "0"), Number("y", "90"), Number("z", "0")]),
        new("motion.position", Motion, "{~} go to {~} right {x} up {y} back {z}", "Self.Position", BlockTemplateShape.AssignVector,
            "Self.Position = new Vector3({0}, {1}, {2});", [Number("x", "0"), Number("y", "0"), Number("z", "0")]),
        new("motion.scale", Motion, "set size {~} to wide {x} tall {y} deep {z}", "Self.Scale", BlockTemplateShape.AssignVector,
            "Self.Scale = new Vector3({0}, {1}, {2});", [Number("x", "1"), Number("y", "1"), Number("z", "1")]),
        new("motion.chase", Motion, "chase {target} at {speed} meters each second", "Chase", BlockTemplateShape.Call,
            "Chase({0}, {1});", [Text("target", "Player"), Number("speed", "3")]),
        new("motion.face", Motion, "face {target}", "Face", BlockTemplateShape.Call,
            "Face({0});", [Text("target", "Player")]),
        // A character walks: walls, slopes and gravity stop it, unlike "move".
        new("motion.walk-input", Motion, "walk with the move keys at {speed} and jump {height}", "WalkWithInput",
            BlockTemplateShape.Call, "WalkWithInput({0}, {1});", [Number("speed", "5"), Number("height", "1.2")]),
        new("motion.walk", Motion, "walk right {x} back {z} meters each second", "Walk", BlockTemplateShape.Call,
            "Walk({0}, {1});", [Number("x", "0"), Number("z", "-2")]),
        new("looks.visible", Looks, "{~} {~} {visible}", "Self.Visible", BlockTemplateShape.Assign,
            "Self.Visible = {0};", [Toggle("visible")]),
        new("looks.color", Looks, "set color of {~} to {~} {color}", "Self.Color", BlockTemplateShape.AssignColor,
            "Self.Color = Color.{0};", [new("color", BlockSlotKind.Color, "Gold")]),
        // A sprite's own clips: "attack" plays once, then it runs or stands again.
        new("looks.play-animation", Looks, "play animation {clip}", "Self.PlayAnimation", BlockTemplateShape.Call,
            "Self.PlayAnimation({0});", [Text("clip", "attack")])
            { Description = "A clip that does not loop plays once. One that loops plays until the animation chooses again." },
        new("looks.stop-animation", Looks, "let the animation choose its clip again", "Self.StopAnimation",
            BlockTemplateShape.Call, "Self.StopAnimation();", []),
        new("control.if-animation", Control, "if animation {clip} is playing", "Self.IsPlayingAnimation",
            BlockTemplateShape.IfCall, "if (Self.IsPlayingAnimation({0}))\n{{\n}}", [Text("clip", "attack")]),
        new("control.animation-event", Control, "when the animation reaches {event}", "Self.AnimationEvent",
            BlockTemplateShape.IfCall, "if (Self.AnimationEvent({0}))\n{{\n}}", [Text("event", "hit")])
            { Description = "Runs once each time the animation shows a frame marked with this event." },
        new("game.say", Looks, "write {message} in the output", "Log.Info", BlockTemplateShape.Call,
            "Log.Info({0});", [Text("message", "Hello")]),
        new("game.active", Game, "keep {~} in the game {active}", "Self.Active", BlockTemplateShape.Assign,
            "Self.Active = {0};", [Toggle("active")]),
        new("game.destroy", Game, "remove {~}", "Self.Destroy", BlockTemplateShape.Call,
            "Self.Destroy();", []),
        new("game.destroy-touched", Game, "remove {~}", "other.Destroy", BlockTemplateShape.Call,
            "other.Destroy();", []),
        new("game.broadcast", Game, "send message {message}", "Broadcast", BlockTemplateShape.Call,
            "Broadcast({0});", [Text("message", "start")]),
        new("game.spawn", Game, "make a new {name}", "World.Spawn", BlockTemplateShape.Call,
            "World.Spawn({0});", [Text("name", "Cube")]),
        // A hidden object in the scene works as a template: its copies are shown.
        new("game.copy", Game, "make a copy of {target} {~}", "Copy", BlockTemplateShape.Call,
            "Copy({0});", [Text("target", "Coin")]),
        new("game.copy-at", Game, "make a copy of {target} {~} right {x} up {y} back {z}", "CopyAt", BlockTemplateShape.Call,
            "CopyAt({0}, {1}, {2}, {3});", [Text("target", "Coin"), Number("x", "0"), Number("y", "1"), Number("z", "0")]),
        // A queued request: the rest of this update still runs in the old scene.
        new("game.load-scene", Game, "go to scene {name}", "World.LoadScene", BlockTemplateShape.Call,
            "World.LoadScene({0});", [Text("name", "Level2")])
            { Description = "Shared values stay. In multiplayer the server decides and everyone moves together." },
        // A door between scenes, 2D or 3D: the next scene learns which door it was.
        new("game.load-scene-at", Game, "go to scene {name} and arrive at {entry}", "World.LoadScene", BlockTemplateShape.Call,
            "World.LoadScene({0}, {1});", [Text("name", "House"), Text("entry", "Front Door")])
            { Description = "There, a player that starts at the door it came in by starts at the object with this name." },
        new("game.arrive", Game, "start at the door I came in by", "ArriveAtEntry", BlockTemplateShape.Call,
            "ArriveAtEntry();", [])
            { Description = "Moves this object to the entry the last scene named. Nothing moves when there was none." },
        new("game.restart-scene", Game, "start this scene again", "World.RestartScene", BlockTemplateShape.Call,
            "World.RestartScene();", [])
            { Description = "Everything goes back to how the scene starts. Shared values, such as a best score, stay." },
        // The same per-behavior motion take is shared by blocks and C#.
        new("replay.record", Game, "record this object's motion", "Replay.StartRecording", BlockTemplateShape.Call,
            "Replay.StartRecording();", []),
        new("replay.finish", Game, "finish recording motion", "Replay.StopRecording", BlockTemplateShape.Call,
            "Replay.StopRecording();", []),
        new("replay.play", Game, "play motion on {ghost}", "Replay.Play", BlockTemplateShape.Call,
            "Replay.Play({0});", [Text("ghost", "Ghost")])
            { Description = "Use a separate visual object with the same parent, without physics or scripts." },
        new("replay.pause", Game, "{~} the replay", "Replay.Pause", BlockTemplateShape.Call,
            "Replay.Pause();", []),
        new("replay.resume", Game, "{~} the replay", "Replay.Resume", BlockTemplateShape.Call,
            "Replay.Resume();", []),
        new("replay.seek", Game, "go to {seconds} seconds in replay", "Replay.Seek", BlockTemplateShape.Call,
            "Replay.Seek({0});", [Number("seconds", "0")]),
        new("replay.stop", Game, "stop replay and restore ghost", "Replay.Stop", BlockTemplateShape.Call,
            "Replay.Stop();", []),
        new("replay.clear", Game, "clear recorded motion", "Replay.Clear", BlockTemplateShape.Call,
            "Replay.Clear();", []),
        new("replay.at-end", Control, "if replay has ended", "Replay.AtEnd", BlockTemplateShape.IfCall,
            "if (Replay.AtEnd())\n{{\n}}", []),
        // Shared values belong to the whole game, such as the score.
        new("variable.shared-set", Variables, "set game number {name} to {value}", "Shared.Set", BlockTemplateShape.Call,
            "Shared.Set({0}, {1});", [Text("name", "score"), Number("value", "0")])
            { Description = "A number for the whole game while it runs. Every behavior can read and change it. It is not saved or sent to other players." },
        new("control.if-shared", Control, "if game number {name} is at least {value}", "Shared.AtLeast",
            BlockTemplateShape.IfCall, "if (Shared.AtLeast({0}, {1}))\n{{\n}}",
            [Text("name", "score"), Number("value", "10")]),
        new("variable.shared-change", Variables, "change game number {name} by {amount}", "Shared.Change",
            BlockTemplateShape.Call, "Shared.Change({0}, {1});", [Text("name", "score"), Number("amount", "1")])
            { Description = "Adds to a game number. A negative amount takes away." },
        new("variable.let", Variables, "make {name} start at {value}", "", BlockTemplateShape.Generic,
            "var {0} = {1};", [new("name", BlockSlotKind.Name, "value"), Number("value", "0")]),
        new("variable.set", Variables, "set {variable} to {value}", "", BlockTemplateShape.Generic,
            "{0} = {1};", [new("variable", BlockSlotKind.Variable, ""), Number("value", "0")]),
        new("variable.change", Variables, "{~} {variable} by {value}", "", BlockTemplateShape.Generic,
            "{0} += {1};", [new("variable", BlockSlotKind.Variable, ""), Number("value", "1")]),
        new("variable.reduce", Variables, "{~} {variable} by {value}", "", BlockTemplateShape.Generic,
            "{0} -= {1};", [new("variable", BlockSlotKind.Variable, ""), Number("value", "1")]),
        // Everything below reads back by its own C#: a statement with the same
        // syntax as a block's code shows as that block. The more exact blocks
        // come first, so "slide to" is found before "move toward".

        // Motion
        // One block moves a distance in a direction; the direction is its
        // word. Forward and back are the way the object faces.
        Pattern("motion.step", Motion, "move {~} {meters} meters {~}", "Self.Position += Self.Forward * {0};",
            [Number("meters", "1")], description: "Moves the way the object faces."),
        Pattern("motion.step-back", Motion, "move {~} {meters} meters {~}", "Self.Position -= Self.Forward * {0};",
            [Number("meters", "1")], description: "Moves away from the way the object faces."),
        Pattern("motion.step-each-second", Motion, "move {~} {speed} meters {~}",
            "Self.Position += {0} * Self.Forward;", [Rate("speed", "2")],
            description: "Moves the way the object faces, the same distance each second at any frame rate."),
        Pattern("motion.step-back-each-second", Motion, "move {~} {speed} meters {~}",
            "Self.Position -= {0} * Self.Forward;", [Rate("speed", "2")],
            description: "Moves away from the way the object faces, the same distance each second at any frame rate."),
        Pattern("motion.rise-each-second", Motion, "move {~} {speed} meters {~}",
            "Self.Position += {0} * Vector3.Up;", [Rate("speed", "2")]),
        Pattern("motion.lower-each-second", Motion, "move {~} {speed} meters {~}",
            "Self.Position += {0} * Vector3.Down;", [Rate("speed", "2")]),
        Pattern("motion.shift-each-second", Motion, "move {~} {speed} meters {~}",
            "Self.Position += {0} * Vector3.Right;", [Rate("speed", "2")]),
        Pattern("motion.shift-left-each-second", Motion, "move {~} {speed} meters {~}",
            "Self.Position += {0} * Vector3.Left;", [Rate("speed", "2")]),
        Pattern("motion.rise", Motion, "move {~} {meters} meters {~}", "Self.Position += Vector3.Up * {0};",
            [Number("meters", "1")]),
        Pattern("motion.lower", Motion, "move {~} {meters} meters {~}", "Self.Position += Vector3.Down * {0};",
            [Number("meters", "1")]),
        Pattern("motion.shift", Motion, "move {~} {meters} meters {~}", "Self.Position += Vector3.Right * {0};",
            [Number("meters", "1")]),
        Pattern("motion.shift-left", Motion, "move {~} {meters} meters {~}", "Self.Position += Vector3.Left * {0};",
            [Number("meters", "1")]),
        Pattern("motion.slide-to", Motion, "slide to right {x} up {y} back {z} at {speed} meters each second",
            "Self.MoveTowards({0}, {1}, {2}, {3} * Time.Delta);",
            [Number("x", "0"), Number("y", "0"), Number("z", "0"), Number("speed", "2")],
            description: "Call it every frame; it stops on arrival."),
        Pattern("motion.go-to-object", Motion, "{~} go to {~} {target}", "Self.Position = World.Find({0}).Position;",
            [Text("target", "Player")], description: "Jumps to the object with this scene id."),
        Pattern("motion.set-x", Motion, "set my {~} position to {x} meters", "Self.Position = Self.Position with {{ X = {0} }};",
            [Number("x", "0")]),
        Pattern("motion.set-y", Motion, "set my {~} position to {y} meters", "Self.Position = Self.Position with {{ Y = {0} }};",
            [Number("y", "0")]),
        Pattern("motion.set-z", Motion, "set my {~} position to {z} meters", "Self.Position = Self.Position with {{ Z = {0} }};",
            [Number("z", "0")]),
        Pattern("motion.face-direction", Motion, "{~} {degrees} degrees",
            "Self.Rotation = Self.Rotation with {{ Y = {0} }};", [Number("degrees", "90")],
            description: "0 faces forward; the turn is around the up axis."),
        new("motion.rotation", Motion, "{~} tip {x} turn {y} roll {z} degrees", "Self.Rotation",
            BlockTemplateShape.AssignVector, "Self.Rotation = new Vector3({0}, {1}, {2});",
            [Number("x", "0"), Number("y", "0"), Number("z", "0")]),

        // Looks
        Pattern("looks.toggle", Looks, "{~} {~} between shown and hidden", "Self.Visible = !Self.Visible;", []),
        Pattern("looks.grow", Looks, "{~} size by {amount}", "Self.Scale += Vector3.One * {0};",
            [Number("amount", "0.1")], description: "A negative number shrinks the object."),
        Pattern("looks.size-percent", Looks, "set size {~} to {percent} percent", "Self.Scale = Vector3.One * ({0} / 100f);",
            [Number("percent", "100")]),
        Pattern("looks.multiply-size", Looks, "{~} size by {times}", "Self.Scale *= {0};", [Number("times", "2")]),
        Pattern("looks.opacity", Looks, "fade to {amount}", "Self.Color = Self.Color with {{ A = {0} }};",
            [Number("amount", "0.5")], description: "1 is solid, 0 is invisible."),
        Pattern("looks.blend", Looks, "blend color toward {color} by {amount}",
            "Self.Color = Color.Lerp(Self.Color, Color.{0}, {1});", [ColorName("color", "Red"), Number("amount", "0.1")],
            description: "0 keeps the color, 1 takes the new one."),
        Pattern("looks.hex", Looks, "set color of {~} to {~} {hex}", "Self.Color = Color.FromHex({0});",
            [Text("hex", "#1F5EFF")]),
        new("looks.light-brightness", Looks, "set light brightness to {value}", "Self.LightIntensity",
            BlockTemplateShape.Assign, "Self.LightIntensity = {0};", [Number("value", "1")]),
        new("looks.light-color", Looks, "set light color to {color}", "Self.LightColor",
            BlockTemplateShape.AssignColor, "Self.LightColor = Color.{0};", [ColorName("color", "Yellow")]),
        new("looks.light-range", Looks, "set light reach to {meters} meters", "Self.LightRange",
            BlockTemplateShape.Assign, "Self.LightRange = {0};", [Number("meters", "10")]),

        // Detect: what is around the object, the keys and the clock.
        Pattern("detect.if-exists", Detect, "if {target} is in the game", "if (World.Find({0}).Exists)\n{{\n}}",
            [Text("target", "Coin")]),
        Pattern("detect.if-shown", Detect, "if I am shown", "if (Self.Visible)\n{{\n}}", []),
        Pattern("detect.if-pushed", Detect, "if {action} is pushed more than {amount}",
            "if (Input.Value({0}) > {1})\n{{\n}}", [Text("action", "Throttle"), Number("amount", "0.5")]),
        Pattern("detect.if-ahead", Detect, "if something is ahead within {meters} meters",
            "if (Self.Raycast(Self.Forward, {0}, out var hit))\n{{\n}}", [Number("meters", "5")], level: "Low",
            description: "Inside, hit.Object is what was hit and hit.Distance how far it is."),
        Pattern("detect.distance", Detect, "set {variable} to the distance to {target}", "{0} = DistanceTo({1});",
            [Variable(), Text("target", "Player")]),
        Pattern("detect.game-time", Detect, "set {variable} to the game time", "{0} = Time.Elapsed;", [Variable()],
            description: "Seconds since the game started."),
        Pattern("detect.my-x", Detect, "set {variable} to my {~} position", "{0} = Self.Position.X;", [Variable()]),
        Pattern("detect.my-y", Detect, "set {variable} to my {~} position", "{0} = Self.Position.Y;", [Variable()]),
        Pattern("detect.my-z", Detect, "set {variable} to my {~} position", "{0} = Self.Position.Z;", [Variable()]),
        Pattern("detect.input-value", Detect, "set {variable} to how far {action} is pushed",
            "{0} = Input.Value({1});", [Variable(), Text("action", "Throttle")],
            description: "0 when the key or stick is let go, 1 when it is all the way."),
        Pattern("detect.frame", Detect, "set {variable} to the frame number", "{0} = Time.Frame;", [Variable()]),

        // Math: each block works a value out and keeps it in a variable.
        Pattern("math.random", MathCategory, "set {variable} to a random number from {min} to {max}",
            "{0} = Random.Range({1}, {2});", [Variable(), Number("min", "1"), Number("max", "10")],
            description: "Whole numbers leave out the last one; numbers with a point can be anything in between. The same each run."),
        Pattern("math.round", MathCategory, "set {variable} to {value} rounded {~}", "{0} = MathF.Round({1});",
            [Variable(), Number("value", "2.5")]),
        Pattern("math.floor", MathCategory, "set {variable} to {value} rounded {~}", "{0} = MathF.Floor({1});",
            [Variable(), Number("value", "2.5")]),
        Pattern("math.ceiling", MathCategory, "set {variable} to {value} rounded {~}", "{0} = MathF.Ceiling({1});",
            [Variable(), Number("value", "2.5")]),
        Pattern("math.absolute", MathCategory, "set {variable} to {value} without its sign", "{0} = MathF.Abs({1});",
            [Variable(), Number("value", "-3")]),
        Pattern("math.square-root", MathCategory, "set {variable} to the square root of {value}",
            "{0} = MathF.Sqrt({1});", [Variable(), Number("value", "16")]),
        Pattern("math.sine", MathCategory, "set {variable} to the {~} of {degrees} degrees",
            "{0} = MathF.Sin({1} * MathF.PI / 180f);", [Variable(), Number("degrees", "90")]),
        Pattern("math.cosine", MathCategory, "set {variable} to the {~} of {degrees} degrees",
            "{0} = MathF.Cos({1} * MathF.PI / 180f);", [Variable(), Number("degrees", "0")]),
        Pattern("math.remainder", MathCategory, "set {variable} to the remainder of {a} divided by {b}",
            "{0} = {1} % {2};", [Variable(), Number("a", "7"), Number("b", "3")]),
        Pattern("math.clamp", MathCategory, "set {variable} to {value} kept between {min} and {max}",
            "{0} = Math.Clamp({1}, {2}, {3});", [Variable(), Number("value", "5"), Number("min", "0"), Number("max", "10")]),
        Pattern("math.smaller", MathCategory, "set {variable} to the {~} of {a} and {b}", "{0} = MathF.Min({1}, {2});",
            [Variable(), Number("a", "1"), Number("b", "2")]),
        Pattern("math.larger", MathCategory, "set {variable} to the {~} of {a} and {b}", "{0} = MathF.Max({1}, {2});",
            [Variable(), Number("a", "1"), Number("b", "2")]),
        Pattern("math.multiply", MathCategory, "multiply {variable} by {value}", "{0} *= {1};",
            [Variable(), Number("value", "2")]),
        Pattern("math.divide", MathCategory, "divide {variable} by {value}", "{0} /= {1};",
            [Variable(), Number("value", "2")]),
        Pattern("math.join", MathCategory, "set {variable} to {first} joined with {second}",
            "{0} = string.Concat({1}, {2});", [Variable(), Text("first", "Score: "), Text("second", "10")],
            description: "For a text variable."),
        Pattern("math.length", MathCategory, "set {variable} to the length of {text}", "{0} = {1}.Length;",
            [Variable(), Text("text", "hello")]),
        Pattern("math.letter", MathCategory, "set {variable} to letter {position} of {text}",
            "{0} = {2}[{1} - 1].ToString();", [Variable(), Number("position", "1"), Text("text", "hello")],
            description: "Letters are counted from 1. For a text variable."),
        Pattern("math.if-chance", MathCategory, "with a {percent} percent chance", "if (Random.Chance({0} / 100f))\n{{\n}}",
            [Number("percent", "50")]),

        // Lists: a list variable holds many numbers or texts in order,
        // counted from 1 like the letters of a text.
        Pattern("list.add", Lists, "add {item} to {list}", "{1}.Add({0});", [Number("item", "1"), List()]),
        Pattern("list.insert", Lists, "insert {item} at position {position} of {list}", "{2}.Insert({1} - 1, {0});",
            [Number("item", "1"), Number("position", "1"), List()]),
        Pattern("list.replace", Lists, "replace item {position} of {list} with {item}", "{1}[{0} - 1] = {2};",
            [Number("position", "1"), List(), Number("item", "1")]),
        Pattern("list.remove-at", Lists, "remove item {position} of {list}", "{1}.RemoveAt({0} - 1);",
            [Number("position", "1"), List()]),
        Pattern("list.remove", Lists, "remove {item} from {list}", "{1}.Remove({0});", [Number("item", "1"), List()]),
        Pattern("list.clear", Lists, "empty {list}", "{0}.Clear();", [List()]),
        Pattern("list.item", Lists, "set {variable} to item {position} of {list}", "{0} = {2}[{1} - 1];",
            [Variable(), Number("position", "1"), List()]),
        Pattern("list.position", Lists, "set {variable} to the position of {item} in {list}",
            "{0} = {2}.IndexOf({1}) + 1;", [Variable(), Number("item", "1"), List()],
            description: "0 when the item is not in the list."),
        Pattern("list.count", Lists, "set {variable} to the number of items in {list}", "{0} = {1}.Count;",
            [Variable(), List()]),
        Pattern("list.if-has", Lists, "if {collection} has {item}", "if ({0}.Contains({1}))\n{{\n}}",
            [new("collection", BlockSlotKind.Variable, ListDefault), Number("item", "1")],
            description: "Works for a list and for a text."),
        new("control.for-each", Control, "for each item in {list}", "", BlockTemplateShape.Generic,
            "foreach (var item in {0})\n{{\n}}", [List()]) { Description = "Runs its blocks once for each item of a list." },

        // Game: another object by its scene id, and copies of this one.
        Pattern("game.object-active", Game, "keep {~} {target} in the game {active}", "World.Find({0}).Active = {1};",
            [Text("target", "Door"), Toggle("active")]),
        Pattern("game.object-shown", Game, "{~} {~} {target} {visible}", "World.Find({0}).Visible = {1};",
            [Text("target", "Door"), Toggle("visible")]),
        Pattern("game.object-color", Game, "set color of {~} {target} to {~} {color}", "World.Find({0}).Color = Color.{1};",
            [Text("target", "Door"), ColorName("color", "Green")]),
        Pattern("game.object-position", Game, "{~} {target} goes to {~} right {x} up {y} back {z}",
            "World.Find({0}).Position = new Vector3({1}, {2}, {3});",
            [Text("target", "Coin"), Number("x", "0"), Number("y", "1"), Number("z", "0")]),
        Pattern("game.object-remove", Game, "remove {~} {target}", "World.Find({0}).Destroy();", [Text("target", "Coin")]),

        // Variables
        Pattern("variable.shared-get", Variables, "set {variable} to game number {name}", "{0} = Shared.Get({1});",
            [Variable(), Text("name", "score")]),

        // Control. The comparisons come last: any if of that shape reads as them.
        new("control.while", Control, "repeat while {condition}", "", BlockTemplateShape.Generic,
            "while ({0})\n{{\n}}", [Condition("false")])
            { Level = "Low", Description = "Repeats inside one frame. To repeat over time, use Forever." },
        Pattern("control.if-not", Control, "if not {condition}", "if (!{0})\n{{\n}}", [Condition("Self.Visible")]),
        Pattern("control.if-and", Control, "if {first} {~} {second}", "if ({0} && {1})\n{{\n}}",
            [Value("first", "true"), Value("second", "true")]),
        Pattern("control.if-or", Control, "if {first} {~} {second}", "if ({0} || {1})\n{{\n}}",
            [Value("first", "true"), Value("second", "false")]),
        Pattern("control.if-more", Control, "if {a} {~} {b}", "if ({0} > {1})\n{{\n}}",
            [Value("a", "Time.Elapsed"), Number("b", "10")]),
        Pattern("control.if-less", Control, "if {a} {~} {b}", "if ({0} < {1})\n{{\n}}",
            [Value("a", "Time.Elapsed"), Number("b", "10")]),
        Pattern("control.if-equals", Control, "if {a} {~} {b}", "if ({0} == {1})\n{{\n}}",
            [Value("a", "Shared.Get(\"score\")"), Number("b", "10")]),
    ];

    public static bool IsPackageEvent(string name) => name is
        "OnPausedUpdate" or "OnCloneStart" or "OnCloneCreated" or "OnCloneRemoved" or
        "OnCloneGroupEmpty" or "OnCloneSignal";

    /// <summary>The events a behavior can react to, in the order they are shown.</summary>
    public static readonly (string Method, string Label, string Signature)[] EventMethods =
    [
        ("OnCreate", "When I appear", "public override void OnCreate()"),
        ("OnStart", "When the game starts", "public override void OnStart()"),
        ("OnUpdate", "Forever", "public override void OnUpdate(float deltaTime)"),
        ("OnCloneStart", "When I start as a clone", "public override void OnCloneStart()"),
        ("OnCloneCreated", "When I make a clone", "public override void OnCloneCreated()"),
        ("OnCloneRemoved", "When one of my clones is removed", "public override void OnCloneRemoved()"),
        ("OnCloneGroupEmpty", "When my clone group becomes empty", "public override void OnCloneGroupEmpty()"),
        ("OnCloneSignal", "When a clone signal arrives", "public override void OnCloneSignal()"),
        ("OnPausedUpdate", "While the game is paused", "public override void OnPausedUpdate()"),
        ("OnDestroy", "When I am removed", "public override void OnDestroy()"),
        ("OnTouch", "When I touch something", "public override void OnTouch(GameObject other)"),
        ("OnTouchEnd", "When I stop touching something", "public override void OnTouchEnd(GameObject other)"),
        ("OnClick", "When I am clicked", "public override void OnClick()"),
        // Qualified, because games often have a behavior called Player.
        ("OnPlayerJoined", "When a player joins", "public override void OnPlayerJoined(SagaEngine.Scripting.Player player)"),
        ("OnPlayerLeft", "When a player leaves", "public override void OnPlayerLeft(SagaEngine.Scripting.Player player)"),
    ];

    private const string FieldsSegment = "@fields";
    private const string ElseSegment = "e";

    // ─── Describing one statement ───────────────────────────────────────────

    /// <summary>One value box: the node it shows and the node an edit replaces.</summary>
    private sealed record Slot(string Name, BlockSlotKind Kind, ExpressionSyntax Node, SyntaxNode EditTarget,
        string Value, bool Editable)
    {
        /// <summary>The value block this box's C# reads as, if any: its id, whether it is a condition, its words.</summary>
        public ValueBlock? Block { get; init; }
    }

    /// <summary>A body a block holds: an if's then and else, a loop's body.</summary>
    private sealed record Body(string Key, string Label, StatementSyntax Statement);

    private sealed record Token(string Kind, string Text, int Slot = -1);

    private sealed class Description
    {
        public string TemplateId = "";
        public string Category = Code;
        public string Label = "";
        public string Level = "";
        public List<Token> Words = [];
        public List<Slot> Slots = [];
        public List<Body> Bodies = [];
        /// <summary>Where the C# shown on the block ends (a container shows only its header).</summary>
        public int HeaderEnd;
    }

    private static Description Describe(StatementSyntax statement)
    {
        var description = DescribeShape(statement) ?? new Description { Words = [new Token("code", statement.ToString())] };
        description.HeaderEnd = description.Bodies.Count > 0 ? description.Bodies[0].Statement.SpanStart : statement.Span.End;
        if (statement is IfStatementSyntax { Else: not null } branch && description.Bodies.Count > 0)
            description.HeaderEnd = description.Bodies[0].Statement.SpanStart;
        return description;
    }

    private static Description? DescribeShape(StatementSyntax statement)
    {
        if (MatchTemplate(statement) is { } match) return match;
        switch (statement)
        {
        case IfStatementSyntax branch:
        {
            var description = new Description { TemplateId = branch.Else is null ? "control.if" : "control.if-else", Category = Control };
            description.Words.Add(new Token("kw", "if"));
            AddSlot(description, "condition", BlockSlotKind.Expression, branch.Condition);
            // One block: its word says whether it has an otherwise part.
            description.Words.Add(new Token("choice", branch.Else is null ? "then" : "then, otherwise"));
            description.Bodies.Add(new Body("", "", branch.Statement));
            if (branch.Else is { } otherwise) description.Bodies.Add(new Body(ElseSegment, "otherwise", otherwise.Statement));
            return description;
        }
        case WhileStatementSyntax loop:
        {
            var description = new Description { TemplateId = "control.while", Category = Control };
            description.Words.Add(new Token("kw", "repeat while"));
            AddSlot(description, "condition", BlockSlotKind.Expression, loop.Condition);
            description.Bodies.Add(new Body("", "", loop.Statement));
            return description;
        }
        case DoStatementSyntax loop:
        {
            var description = new Description { TemplateId = "control.do", Category = Control };
            description.Words.Add(new Token("kw", "repeat, then check"));
            AddSlot(description, "condition", BlockSlotKind.Expression, loop.Condition);
            description.Bodies.Add(new Body("", "", loop.Statement));
            return description;
        }
        case ForStatementSyntax loop:
        {
            var description = new Description { TemplateId = "control.for", Category = Control };
            if (RepeatCount(loop) is { } count)
            {
                description.TemplateId = "control.repeat";
                description.Words.Add(new Token("kw", "repeat"));
                AddSlot(description, "times", BlockSlotKind.Number, count);
                description.Words.Add(new Token("w", "times"));
            }
            else
            {
                description.Words.Add(new Token("kw", "for"));
                description.Words.Add(new Token("code", Header(loop, loop.Statement)));
            }
            description.Bodies.Add(new Body("", "", loop.Statement));
            return description;
        }
        case ForEachStatementSyntax loop:
        {
            var description = new Description { TemplateId = "control.for-each", Category = Control };
            description.Words.Add(new Token("kw", "for each"));
            description.Words.Add(new Token("var", loop.Identifier.Text));
            description.Words.Add(new Token("w", "in"));
            AddSlot(description, "list", BlockSlotKind.Expression, loop.Expression);
            description.Bodies.Add(new Body("", "", loop.Statement));
            return description;
        }
        case ReturnStatementSyntax { Expression: null }:
            return new Description { TemplateId = "control.stop", Category = Control, Words = [new Token("kw", "stop")] };
        case ReturnStatementSyntax { Expression: { } value }:
        {
            var description = new Description { TemplateId = "control.return", Category = Control };
            description.Words.Add(new Token("kw", "return"));
            AddSlot(description, "value", BlockSlotKind.Expression, value);
            return description;
        }
        case BreakStatementSyntax:
            return new Description { TemplateId = "control.break", Category = Control, Words = [new Token("kw", "stop repeating")] };
        case ContinueStatementSyntax:
            return new Description { TemplateId = "control.continue", Category = Control, Words = [new Token("kw", "next round")] };
        case LocalDeclarationStatementSyntax { Declaration.Variables: [{ Initializer: { } initializer } variable] } local
            when !local.UsingKeyword.IsKind(SyntaxKind.UsingKeyword) && local.AwaitKeyword == default:
        {
            var description = new Description { TemplateId = "variable.let", Category = Variables };
            description.Words.Add(new Token("kw", local.IsConst ? "make the constant" : "make"));
            description.Words.Add(new Token("var", variable.Identifier.Text));
            description.Words.Add(new Token("w", "start at"));
            AddSlot(description, "value", BlockSlotKind.Number, initializer.Value);
            return description;
        }
        case ExpressionStatementSyntax { Expression: var expression }:
            return DescribeExpressionStatement(expression);
        default:
            return null;
        }
    }

    private static Description? DescribeExpressionStatement(ExpressionSyntax expression)
    {
        switch (expression)
        {
        case AssignmentExpressionSyntax assignment:
        {
            var target = assignment.Left.ToString();
            var description = new Description { Category = TargetCategory(target) };
            switch (assignment.Kind())
            {
            case SyntaxKind.SimpleAssignmentExpression:
                description.TemplateId = "variable.set";
                description.Words.Add(new Token("kw", "set"));
                description.Words.Add(new Token("var", target));
                description.Words.Add(new Token("w", "to"));
                break;
            case SyntaxKind.AddAssignmentExpression:
                description.TemplateId = "variable.change";
                description.Words.Add(new Token("choice", "change"));
                description.Words.Add(new Token("var", target));
                description.Words.Add(new Token("w", "by"));
                break;
            case SyntaxKind.SubtractAssignmentExpression:
                description.TemplateId = "variable.reduce";
                description.Words.Add(new Token("choice", "reduce"));
                description.Words.Add(new Token("var", target));
                description.Words.Add(new Token("w", "by"));
                break;
            default:
                description.TemplateId = "variable.update";
                description.Words.Add(new Token("kw", "set"));
                description.Words.Add(new Token("var", target));
                description.Words.Add(new Token("w", assignment.OperatorToken.Text));
                break;
            }
            AddSlot(description, "value", BlockSlotKind.Number, assignment.Right);
            return description;
        }
        case PostfixUnaryExpressionSyntax { Operand: var operand } step
            when step.IsKind(SyntaxKind.PostIncrementExpression) || step.IsKind(SyntaxKind.PostDecrementExpression):
        {
            var up = step.IsKind(SyntaxKind.PostIncrementExpression);
            return new Description
            {
                TemplateId = up ? "variable.increase" : "variable.decrease",
                Category = TargetCategory(operand.ToString()),
                Words = [new Token("kw", up ? "add 1 to" : "take 1 from"), new Token("var", operand.ToString())],
            };
        }
        case PrefixUnaryExpressionSyntax { Operand: var operand } step
            when step.IsKind(SyntaxKind.PreIncrementExpression) || step.IsKind(SyntaxKind.PreDecrementExpression):
        {
            var up = step.IsKind(SyntaxKind.PreIncrementExpression);
            return new Description
            {
                TemplateId = up ? "variable.increase" : "variable.decrease",
                Category = TargetCategory(operand.ToString()),
                Words = [new Token("kw", up ? "add 1 to" : "take 1 from"), new Token("var", operand.ToString())],
            };
        }
        case InvocationExpressionSyntax call:
        {
            var callee = call.Expression.ToString();
            var description = new Description { TemplateId = "call", Category = CallCategory(callee) };
            description.Words.Add(new Token("fn", Flat(call.Expression)));
            var index = 0;
            foreach (var argument in call.ArgumentList.Arguments)
            {
                var name = argument.NameColon?.Name.Identifier.Text ?? "value" + (++index).ToString(CultureInfo.InvariantCulture);
                if (argument.NameColon is not null) description.Words.Add(new Token("w", name + ":"));
                AddSlot(description, name, BlockSlotKind.Expression, argument.Expression,
                    editable: argument.RefKindKeyword == default);
            }
            return description;
        }
        case AwaitExpressionSyntax:
        default:
            return null;
        }
    }

    /// <summary>A template whose call or target the statement starts with.</summary>
    private static Description? MatchTemplate(StatementSyntax statement)
    {
        BlockTemplate? template = null;
        ExpressionSyntax[] values = [];
        StatementSyntax? body = null;
        if (statement is IfStatementSyntax { Else: null } branch && branch.Condition is InvocationExpressionSyntax condition)
        {
            // Questions can be overloaded too, e.g. a slot number or a file name.
            var called = CalledMethod(condition);
            template = AllTemplates.FirstOrDefault(item => item.Shape == BlockTemplateShape.IfCall &&
                item.Target == Flat(condition.Expression) && item.Slots.Length == condition.ArgumentList.Arguments.Count &&
                (item.Library.Length == 0 || called is null || called == item.DocumentationId || item.DocumentationId.Length == 0));
            values = condition.ArgumentList.Arguments.Select(item => item.Expression).ToArray();
            body = branch.Statement;
        }
        else if (statement is ExpressionStatementSyntax { Expression: InvocationExpressionSyntax call })
        {
            values = call.ArgumentList.Arguments.Select(item => item.Expression).ToArray();
            // A call whose values are all "N * Time.Delta" (or 0) is the
            // each-second block; any other call is the plain one.
            var perSecond = values.Any(IsRate) && values.All(item => PlainValue(BlockSlotKind.Rate, item).Value is not null);
            // A library block names one method: when the call can be resolved,
            // only that method's block matches, so overloads stay apart.
            var called = CalledMethod(call);
            template = AllTemplates.FirstOrDefault(item => item.Shape == BlockTemplateShape.Call &&
                item.Target == Flat(call.Expression) && item.Slots.Length == call.ArgumentList.Arguments.Count &&
                (item.Library.Length > 0
                    ? called is null || called == item.DocumentationId || item.DocumentationId.Length == 0
                    : item.Slots.Any(slot => slot.Kind == BlockSlotKind.Rate) == perSecond) &&
                call.ArgumentList.Arguments.All(argument => argument.NameColon is null && argument.RefKindKeyword == default));
            if (template is { ArgumentOrder: { } order } && order.Length == values.Length)
                values = order.Select(position => values[position]).ToArray();
        }
        else if (statement is ExpressionStatementSyntax
                 { Expression: AssignmentExpressionSyntax { RawKind: (int)SyntaxKind.SimpleAssignmentExpression } assignment })
        {
            var target = Flat(assignment.Left);
            foreach (var candidate in AllTemplates.Where(item => item.Target == target))
            {
                if (candidate.Shape is BlockTemplateShape.Assign or BlockTemplateShape.AssignColor)
                {
                    template = candidate;
                    values = [assignment.Right];
                    break;
                }
                if (candidate.Shape == BlockTemplateShape.AssignVector && assignment.Right is BaseObjectCreationExpressionSyntax
                        { ArgumentList.Arguments.Count: 3 } creation &&
                    (creation is ImplicitObjectCreationExpressionSyntax ||
                     creation is ObjectCreationExpressionSyntax { Type: var created } && Flat(created) == "Vector3"))
                {
                    template = candidate;
                    values = creation.ArgumentList!.Arguments.Select(item => item.Expression).ToArray();
                    break;
                }
            }
        }
        // An assignment that shows C# in its box, such as "show !Self.Visible",
        // reads better as a block of its own shape when there is one.
        // A library call keeps its block unless a block of a more exact
        // shape names it, such as "slide to" for MoveTowards at a speed.
        if (template is null ||
            template.Shape is BlockTemplateShape.Assign or BlockTemplateShape.AssignColor or BlockTemplateShape.AssignVector &&
            values.Select((value, index) => PlainValue(template.Slots[index].Kind, value).Value).Any(value => value is null) ||
            template.Library.Length > 0)
        {
            if (MatchPattern(statement, anchoredOnly: template is not null) is { } pattern) return pattern;
            if (template is null) return null;
        }
        var description = new Description
        {
            TemplateId = template.Id, Category = template.Category, Label = template.Label, Level = template.Level,
        };
        var slotIndex = 0;
        var markIndex = 0;
        foreach (var part in SplitLabel(template.Label))
        {
            if (part == ChoiceMark)
            {
                description.Words.Add(ChoiceToken(template, markIndex++));
            }
            else if (part.StartsWith('{'))
            {
                var slot = template.Slots[slotIndex];
                AddSlot(description, slot.Name, slot.Kind, values[slotIndex]);
                ++slotIndex;
            }
            else
            {
                description.Words.Add(new Token(description.Words.Count == 0 && template.Shape == BlockTemplateShape.IfCall
                    ? "kw" : "w", part));
            }
        }
        if (body is not null) description.Bodies.Add(new Body("", "", body));
        return description;
    }

    private const string PatternSlot = "__sagaSlot";

    /// <summary>Each pattern template's code parsed once, with its values as named holes.</summary>
    private static readonly Dictionary<string, StatementSyntax> PatternTrees = new(StringComparer.Ordinal);

    private static StatementSyntax PatternTree(BlockTemplate template)
    {
        lock (PatternTrees)
        {
            if (!PatternTrees.TryGetValue(template.Id, out var tree))
            {
                var holes = Enumerable.Range(0, template.Slots.Length)
                    .Select(index => (object)(PatternSlot + index.ToString(CultureInfo.InvariantCulture))).ToArray();
                tree = SyntaxFactory.ParseStatement(string.Format(CultureInfo.InvariantCulture, template.Code, holes));
                PatternTrees[template.Id] = tree;
            }
            return tree;
        }
    }

    /// <summary>
    /// The first pattern block with the statement's syntax, in palette order.
    /// </summary>
    /// <param name="anchoredOnly">Only blocks that name what they call, so
    /// "add {item} to {list}" does not take a library's own Add.</param>
    private static Description? MatchPattern(StatementSyntax statement, bool anchoredOnly = false)
    {
        foreach (var template in AllTemplates)
        {
            if (template.Shape != BlockTemplateShape.Pattern) continue;
            if (anchoredOnly && PatternTree(template).DescendantNodes().OfType<MemberAccessExpressionSyntax>()
                    .Any(access => access.Expression is IdentifierNameSyntax receiver && HoleIndex(receiver) is not null))
                continue;
            var values = new ExpressionSyntax?[template.Slots.Length];
            var bodies = new List<StatementSyntax>();
            if (!SameShape(PatternTree(template), statement, values, bodies) || values.Any(value => value is null))
                continue;
            var description = new Description
            {
                TemplateId = template.Id, Category = template.Category, Label = template.Label, Level = template.Level,
            };
            var slotIndex = 0;
            var markIndex = 0;
            foreach (var part in SplitLabel(template.Label))
            {
                if (part == ChoiceMark)
                {
                    description.Words.Add(ChoiceToken(template, markIndex++));
                }
                else if (part.StartsWith('{'))
                {
                    var slot = template.Slots[slotIndex];
                    AddSlot(description, slot.Name, slot.Kind, values[slotIndex]!);
                    ++slotIndex;
                }
                else
                {
                    description.Words.Add(new Token(description.Words.Count == 0 && bodies.Count > 0 ? "kw" : "w", part));
                }
            }
            foreach (var body in bodies) description.Bodies.Add(new Body("", "", body));
            return description;
        }
        return null;
    }

    /// <summary>
    /// Whether <paramref name="node"/> has the syntax of <paramref name="pattern"/>:
    /// the same kinds and tokens, trivia aside. A hole takes any value (the
    /// same one each time it appears), Color.{hole} any color name, and an
    /// empty body any statement.
    /// </summary>
    private static bool SameShape(SyntaxNode pattern, SyntaxNode node, ExpressionSyntax?[] values,
        List<StatementSyntax> bodies)
    {
        if (pattern is IdentifierNameSyntax hole && HoleIndex(hole) is { } index && node is ExpressionSyntax value)
            return Bind(values, index, value);
        if (pattern is MemberAccessExpressionSyntax
                { Expression: IdentifierNameSyntax { Identifier.Text: "Color" }, Name: IdentifierNameSyntax colorHole } &&
            HoleIndex(colorHole) is { } colorIndex)
        {
            return node is MemberAccessExpressionSyntax { Expression: IdentifierNameSyntax { Identifier.Text: "Color" } } color &&
                   Bind(values, colorIndex, color);
        }
        if (pattern is BlockSyntax { Statements.Count: 0 } && pattern.Parent is StatementSyntax &&
            node is StatementSyntax body)
        {
            bodies.Add(body);
            return true;
        }
        if (pattern.RawKind != node.RawKind) return false;
        var expected = pattern.ChildNodesAndTokens();
        var actual = node.ChildNodesAndTokens();
        if (expected.Count != actual.Count) return false;
        for (var child = 0; child < expected.Count; ++child)
        {
            var (want, have) = (expected[child], actual[child]);
            if (want.IsToken != have.IsToken) return false;
            if (want.IsToken)
            {
                if (want.RawKind != have.RawKind || want.AsToken().ValueText != have.AsToken().ValueText) return false;
            }
            else if (!SameShape(want.AsNode()!, have.AsNode()!, values, bodies))
            {
                return false;
            }
        }
        return true;
    }

    private static int? HoleIndex(IdentifierNameSyntax name) =>
        name.Identifier.Text.StartsWith(PatternSlot, StringComparison.Ordinal) &&
        int.TryParse(name.Identifier.Text.AsSpan(PatternSlot.Length), NumberStyles.None, CultureInfo.InvariantCulture,
            out var index) ? index : null;

    private static bool Bind(ExpressionSyntax?[] values, int index, ExpressionSyntax value)
    {
        if (index >= values.Length) return false;
        if (values[index] is { } bound) return Flat(bound) == Flat(value);
        values[index] = value;
        return true;
    }

    private static IEnumerable<string> SplitLabel(string label)
    {
        var start = 0;
        while (start < label.Length)
        {
            var open = label.IndexOf('{', start);
            if (open < 0) { yield return label[start..].Trim(); yield break; }
            if (open > start && label[start..open].Trim() is { Length: > 0 } words) yield return words;
            var close = label.IndexOf('}', open);
            yield return label[open..(close + 1)];
            start = close + 1;
        }
    }

    private static void AddSlot(Description description, string name, BlockSlotKind kind, ExpressionSyntax node,
        bool editable = true)
    {
        // A template slot keeps its kind only while the C# holds a plain value
        // of that kind; anything else is an expression edited as C# text.
        var (value, target) = PlainValue(kind, node);
        if (value is null)
        {
            if (PlainValue(BlockSlotKind.Number, node) is ({ } number, var numberTarget) && kind == BlockSlotKind.Expression)
                (kind, value, target) = (BlockSlotKind.Number, number, numberTarget);
            else if (PlainValue(BlockSlotKind.Text, node) is ({ } text, var textTarget))
                (kind, value, target) = (BlockSlotKind.Text, text, textTarget);
            else if (PlainValue(BlockSlotKind.Toggle, node) is ({ } toggle, var toggleTarget))
                (kind, value, target) = (BlockSlotKind.Toggle, toggle, toggleTarget);
            else if (PlainValue(BlockSlotKind.Color, node) is ({ } color, var colorTarget))
                (kind, value, target) = (BlockSlotKind.Color, color, colorTarget);
            else
            {
                kind = BlockSlotKind.Expression;
                value = node.ToString();
                target = node;
                editable &= !value.Contains('\n');
            }
        }
        description.Words.Add(new Token("slot", value, description.Slots.Count));
        description.Slots.Add(new Slot(name, kind, node, target, value, editable)
        {
            Block = kind == BlockSlotKind.Expression ? DescribeValue(node) : null,
        });
    }

    /// <summary>The plain value a typed box shows, and the node an edit replaces; null when it is not one.</summary>
    private static (string? Value, SyntaxNode Target) PlainValue(BlockSlotKind kind, ExpressionSyntax value)
    {
        switch (kind)
        {
        case BlockSlotKind.Number:
            var negative = false;
            var number = value;
            if (number is PrefixUnaryExpressionSyntax { RawKind: (int)SyntaxKind.UnaryMinusExpression } minus)
            {
                negative = true;
                number = minus.Operand;
            }
            if (number is not LiteralExpressionSyntax { RawKind: (int)SyntaxKind.NumericLiteralExpression } literal)
                return (null, value);
            // 0.1f is shown as 0.1, the number that was typed, not as the
            // nearest double of the float.
            var plain = literal.Token.Value is float single
                ? double.Parse(single.ToString("R", CultureInfo.InvariantCulture), CultureInfo.InvariantCulture)
                : Convert.ToDouble(literal.Token.Value, CultureInfo.InvariantCulture);
            return ((negative ? -plain : plain).ToString("R", CultureInfo.InvariantCulture), value);
        case BlockSlotKind.Rate:
            if (PlainValue(BlockSlotKind.Number, value) is ({ } zero, _) && zero == "0") return ("0", value);
            if (value is not BinaryExpressionSyntax { RawKind: (int)SyntaxKind.MultiplyExpression } product)
                return (null, value);
            var amount = IsDelta(product.Right) ? product.Left : IsDelta(product.Left) ? product.Right : null;
            // Keep the author's delta source, operand order and trivia outside the amount.
            return amount is null ? (null, value) : PlainValue(BlockSlotKind.Number, amount);
        case BlockSlotKind.Text:
            return value is LiteralExpressionSyntax { RawKind: (int)SyntaxKind.StringLiteralExpression } text &&
                   !text.Token.Text.StartsWith('@') && !text.Token.Text.StartsWith("\"\"\"", StringComparison.Ordinal)
                ? (text.Token.ValueText, value) : (null, value);
        case BlockSlotKind.Toggle:
            return value.Kind() switch
            {
                SyntaxKind.TrueLiteralExpression => ("true", value),
                SyntaxKind.FalseLiteralExpression => ("false", value),
                _ => (null, value),
            };
        case BlockSlotKind.Color:
            return value is MemberAccessExpressionSyntax { Expression: IdentifierNameSyntax { Identifier.Text: "Color" } } color &&
                   ColorNames.Contains(color.Name.Identifier.Text)
                ? (color.Name.Identifier.Text, color.Name) : (null, value);
        case BlockSlotKind.Variable:
            return value is IdentifierNameSyntax ||
                   value is MemberAccessExpressionSyntax access &&
                   access.DescendantNodesAndSelf().All(node => node is MemberAccessExpressionSyntax or IdentifierNameSyntax or ThisExpressionSyntax)
                ? (Flat(value), value) : (null, value);
        default:
            return (null, value);
        }
    }

    /// <summary>Time.Delta, or OnUpdate's deltaTime parameter.</summary>
    private static bool IsDelta(ExpressionSyntax value) =>
        Flat(value) is "Time.Delta" or "deltaTime";

    private static bool IsRate(ExpressionSyntax value) =>
        value is BinaryExpressionSyntax { RawKind: (int)SyntaxKind.MultiplyExpression } product &&
        (IsDelta(product.Left) || IsDelta(product.Right));

    /// <summary>The count of a plain "for (var i = 0; i &lt; N; i++)" loop.</summary>
    private static ExpressionSyntax? RepeatCount(ForStatementSyntax loop)
    {
        if (loop.Declaration is not { Variables: [{ Initializer.Value: LiteralExpressionSyntax start } counter] } ||
            start.Token.ValueText != "0" || loop.Initializers.Count != 0 || loop.Incrementors.Count != 1 ||
            loop.Condition is not BinaryExpressionSyntax { RawKind: (int)SyntaxKind.LessThanExpression } test ||
            test.Left is not IdentifierNameSyntax { Identifier.Text: var tested } || tested != counter.Identifier.Text)
            return null;
        var step = loop.Incrementors[0];
        var counts = step switch
        {
            PostfixUnaryExpressionSyntax { RawKind: (int)SyntaxKind.PostIncrementExpression, Operand: IdentifierNameSyntax name } =>
                name.Identifier.Text == tested,
            PrefixUnaryExpressionSyntax { RawKind: (int)SyntaxKind.PreIncrementExpression, Operand: IdentifierNameSyntax name } =>
                name.Identifier.Text == tested,
            _ => false,
        };
        return counts ? test.Right : null;
    }

    private static string Header(StatementSyntax statement, StatementSyntax body) =>
        statement.ToString()[..(body.SpanStart - statement.SpanStart)].Trim();

    private static string TargetCategory(string target)
    {
        if (target.StartsWith("Self.", StringComparison.Ordinal))
        {
            var member = target["Self.".Length..];
            if (member is "Position" or "Rotation" or "Scale") return Motion;
            if (member is "Color" or "Visible") return Looks;
            return Game;
        }
        return Variables;
    }

    internal static string CategoryForCall(string callee) => CallCategory(callee);

    /// <summary>Calls the built-in blocks already show in words, such as Self.Move.</summary>
    internal static readonly IReadOnlySet<string> BuiltInCallees = Palette
        .Where(template => template.Shape is BlockTemplateShape.Call or BlockTemplateShape.IfCall &&
            template.Target.Length > 0)
        .Select(template => template.Target).ToHashSet(StringComparer.Ordinal);

    private static readonly string[] CategoryOrder =
        [Events, Control, Motion, Looks, Detect, MathCategory, Game, Variables, Lists, Physics, Code];

    private static string CallCategory(string callee)
    {
        var flat = string.Concat(callee.Where(c => !char.IsWhiteSpace(c)));
        var root = flat.StartsWith("Context.", StringComparison.Ordinal) ? flat["Context.".Length..] : flat;
        if (root.StartsWith("Self.", StringComparison.Ordinal))
            return root is "Self.Move" or "Self.Rotate" || root.StartsWith("Self.LookAt", StringComparison.Ordinal) ||
                root.StartsWith("Self.MoveTowards", StringComparison.Ordinal) ? Motion : Game;
        if (root.StartsWith("State.", StringComparison.Ordinal) || root.StartsWith("Configuration.", StringComparison.Ordinal))
            return Variables;
        if (root.StartsWith("Log.", StringComparison.Ordinal) || root.StartsWith("Sound.", StringComparison.Ordinal) ||
            root.StartsWith("Audio.", StringComparison.Ordinal))
            return Looks;
        if (root.StartsWith("Input.", StringComparison.Ordinal)) return Control;
        // com.saga.physics: the high level (Physics.Jump) and the low level (Bodies.AddForce).
        if (root.StartsWith("Physics.", StringComparison.Ordinal) || root.StartsWith("Bodies.", StringComparison.Ordinal))
            return Physics;
        return Game;
    }

    private static string Flat(SyntaxNode node) => string.Concat(node.ToString().Where(c => !char.IsWhiteSpace(c)));

    // ─── Code tokens ────────────────────────────────────────────────────────

    /// <summary>
    /// The block's C# header as coloured tokens, with each value box as one
    /// slot token: what the Code line theme draws.
    /// </summary>
    private static List<Token> CodeTokens(StatementSyntax statement, Description description)
    {
        var tokens = new List<Token>();
        var end = description.HeaderEnd;
        var emitted = new HashSet<int>();
        SyntaxToken previous = default;
        foreach (var token in statement.DescendantTokens())
        {
            if (token.SpanStart >= end) break;
            var slot = description.Slots.FindIndex(item => item.Node.Span.Contains(token.Span));
            if (previous != default && (previous.HasTrailingTrivia || token.HasLeadingTrivia) &&
                (previous.TrailingTrivia.Concat(token.LeadingTrivia).Any(trivia => trivia.IsKind(SyntaxKind.WhitespaceTrivia) ||
                    trivia.IsKind(SyntaxKind.EndOfLineTrivia))))
                tokens.Add(new Token("p", " "));
            previous = token;
            if (slot >= 0)
            {
                if (!emitted.Add(slot))
                {
                    if (tokens.Count > 0 && tokens[^1].Kind == "p" && tokens[^1].Text == " ") tokens.RemoveAt(tokens.Count - 1);
                    continue;
                }
                tokens.Add(new Token("slot", description.Slots[slot].Value, slot));
                continue;
            }
            tokens.Add(new Token(TokenKind(token), token.Text));
        }
        return tokens;
    }

    private static string TokenKind(SyntaxToken token)
    {
        if (token.IsKind(SyntaxKind.TrueKeyword) || token.IsKind(SyntaxKind.FalseKeyword) || token.IsKind(SyntaxKind.NullKeyword))
            return "num";
        if (SyntaxFacts.IsKeywordKind(token.Kind()) || SyntaxFacts.IsContextualKeyword(token.Kind())) return "kw";
        if (token.IsKind(SyntaxKind.NumericLiteralToken)) return "num";
        if (token.IsKind(SyntaxKind.StringLiteralToken) || token.IsKind(SyntaxKind.CharacterLiteralToken) ||
            token.IsKind(SyntaxKind.InterpolatedStringStartToken) || token.IsKind(SyntaxKind.InterpolatedStringTextToken) ||
            token.IsKind(SyntaxKind.InterpolatedStringEndToken))
            return "str";
        if (token.IsKind(SyntaxKind.IdentifierToken))
        {
            if (token.Text is "var" or "nameof" or "await" && token.Parent is IdentifierNameSyntax) return "kw";
            var next = token.GetNextToken();
            if (next.IsKind(SyntaxKind.OpenParenToken)) return "fn";
            var previous = token.GetPreviousToken();
            if (!previous.IsKind(SyntaxKind.DotToken) && token.Text.Length > 0 && char.IsUpper(token.Text[0]) &&
                next.IsKind(SyntaxKind.DotToken))
                return "type";
            return "var";
        }
        return "p";
    }

    // ─── Projection ─────────────────────────────────────────────────────────

    /// <summary>
    /// The blocks of every behavior in <paramref name="root"/>. With a
    /// semantic model of the same text, library methods (found without
    /// markup; [SagaBlock] only adjusts them) and the behaviors' own
    /// functions join the palette, and calls of them show as
    /// those blocks. <paramref name="hidden"/> names symbols whose package is
    /// not enabled; their blocks stay out of the palette.
    /// </summary>
    public static JsonObject Project(SyntaxNode root, SourceText text, SemanticModel? model = null,
        Func<ISymbol, bool>? hidden = null)
    {
        using var scope = Enter(model is not null && model.SyntaxTree == root.SyntaxTree ? model : null, hidden);
        var behaviors = new JsonArray();
        foreach (var type in root.DescendantNodes().OfType<ClassDeclarationSyntax>()
                     .Where(IsBehavior))
        {
            var events = new JsonArray();
            var missing = new JsonArray();
            var shown = new HashSet<MethodDeclarationSyntax>();
            foreach (var (name, label, _) in EventMethods)
            {
                var method = FindEventMethod(type, name);
                if (IsPackageEvent(name) && method is null &&
                    (model?.Compilation.GetTypeByMetadataName("SagaEngine.Scripting.SagaScript")
                        ?.GetMembers(name).FirstOrDefault() is not { } member || hidden?.Invoke(member) != false))
                    continue;
                if (method is null) { missing.Add(name); continue; }
                shown.Add(method);
                events.Add(ProjectMethod(type, method, name, label, "event", text));
            }
            foreach (var method in type.Members.OfType<MethodDeclarationSyntax>())
            {
                if (shown.Contains(method) || method.Body is null) continue;
                if (ActionId(method) is { } action)
                    events.Add(ProjectMethod(type, method, method.Identifier.Text, $"When {action} happens", "action", text));
                else if (!method.Modifiers.Any(SyntaxKind.OverrideKeyword) && IsUniqueName(type, method))
                    events.Add(ProjectMethod(type, method, method.Identifier.Text,
                        $"Function {method.Identifier.Text}{method.ParameterList}", "function", text));
            }
            behaviors.Add(new JsonObject
            {
                ["type"] = type.Identifier.Text,
                ["events"] = events,
                ["missingEvents"] = missing,
                ["variables"] = ProjectFields(type, text),
                // The game numbers it uses, which every behavior and every player shares.
                ["gameNumbers"] = ProjectGameNumbers(type),
                // Blocks with no event, kept as comment lines; they do not run.
                ["loose"] = ProjectLoose(type, text),
            });
        }
        return new JsonObject
        {
            ["behaviors"] = behaviors,
            ["palette"] = PaletteJson(),
            ["values"] = ValuesJson(),
            ["libraryDiagnostics"] = current!.Diagnostics.DeepClone(),
        };
    }

    private static bool IsUniqueName(ClassDeclarationSyntax type, MethodDeclarationSyntax method) =>
        type.Members.OfType<MethodDeclarationSyntax>().Count(item => item.Identifier.Text == method.Identifier.Text) == 1;

    private static JsonArray ProjectFields(ClassDeclarationSyntax type, SourceText text)
    {
        var fields = new JsonArray();
        foreach (var (field, variable) in Fields(type))
        {
            var description = new Description { Category = Variables };
            if (variable.Initializer is { } initializer)
                AddSlot(description, "value", BlockSlotKind.Number, initializer.Value);
            var span = text.Lines.GetLinePositionSpan(field.Span);
            var slots = SlotsJson(description);
            fields.Add(new JsonObject
            {
                ["id"] = type.Identifier.Text + "/" + FieldsSegment + "/" + variable.Identifier.Text,
                ["name"] = variable.Identifier.Text,
                ["type"] = field.Declaration.Type.ToString(),
                ["constant"] = field.Modifiers.Any(SyntaxKind.ConstKeyword),
                ["slots"] = slots,
                ["startLine"] = span.Start.Line + 1,
                ["endLine"] = span.End.Line + 1,
            });
        }
        return fields;
    }

    private static IEnumerable<(FieldDeclarationSyntax Field, VariableDeclaratorSyntax Variable)> Fields(ClassDeclarationSyntax type) =>
        type.Members.OfType<FieldDeclarationSyntax>()
            .Where(field => !field.Modifiers.Any(SyntaxKind.StaticKeyword) || field.Modifiers.Any(SyntaxKind.ConstKeyword))
            .SelectMany(field => field.Declaration.Variables.Select(variable => (field, variable)));

    private static JsonArray PaletteJson()
    {
        var palette = new JsonArray();
        // Grouped by category, in the palette's order, so each heading shows once.
        foreach (var template in AllTemplates.OrderBy(template => Array.IndexOf(CategoryOrder, template.Category)))
        {
            var slots = new JsonArray();
            foreach (var slot in template.Slots)
                slots.Add(new JsonObject { ["name"] = slot.Name, ["kind"] = slot.Kind.ToString(), ["default"] = slot.Default });
            var code = StatementCode(template, template.Slots.Select(slot =>
                slot.Kind == BlockSlotKind.Variable ? "score" :
                template.Library.Length > 0 || template.Shape == BlockTemplateShape.Pattern
                    ? PreviewValue(slot) : slot.Default).ToArray());
            var statement = SyntaxFactory.ParseStatement(code);
            var description = Describe(statement);
            palette.Add(new JsonObject
            {
                ["templateId"] = template.Id,
                ["category"] = template.Category,
                ["label"] = template.Label,
                ["container"] = description.Bodies.Count > 0,
                ["code"] = template.Code.Replace("{{", "{", StringComparison.Ordinal).Replace("}}", "}", StringComparison.Ordinal),
                ["slots"] = slots,
                ["words"] = TokensJson(description.Words),
                ["tokens"] = TokensJson(CodeTokens(statement, description)),
                ["bodies"] = description.Bodies.Count,
                ["library"] = template.Library,
                ["level"] = template.Level,
                ["description"] = template.Description,
                ["ownerType"] = template.OwnerType,
            });
            if (template.Faster.Length > 0) ((JsonObject)palette[^1]!)["faster"] = template.Faster;
            // One block for one job: the palette shows a family's first block;
            // the others are words picked on the block.
            if (FamilyOf(template.Id) is { } family)
            {
                ((JsonObject)palette[^1]!)["family"] = family.Family;
                ((JsonObject)palette[^1]!)["choice"] = string.Join(", ", ChoiceWords(family.Choice));
            }
        }
        return palette;
    }

    /// <summary>A library slot's default as C#, so the preview statement parses as the block it shows.</summary>
    private static string PreviewValue(BlockSlotTemplate slot)
    {
        try { return FormatSlot(slot.Kind, slot.Default); }
        catch (BlockEditException) { return "default"; }
    }

    private static JsonObject ProjectMethod(ClassDeclarationSyntax type, MethodDeclarationSyntax method,
        string name, string label, string kind, SourceText text)
    {
        var id = type.Identifier.Text + "/" + name;
        var span = text.Lines.GetLinePositionSpan(method.Span);
        return new JsonObject
        {
            ["id"] = id,
            ["event"] = name,
            ["label"] = label,
            ["kind"] = kind,
            ["blocks"] = ProjectStatements(id, method.Body?.Statements ?? default, text),
            // What a block added at the end of the event can read.
            ["scope"] = method.Body is null ? new JsonArray() : Scope(null, method.Body),
            ["opaque"] = method.Body is null,
            ["startLine"] = span.Start.Line + 1,
        };
    }

    private static JsonArray ProjectStatements(string parentId, IReadOnlyList<StatementSyntax> statements, SourceText text)
    {
        var blocks = new JsonArray();
        for (var index = 0; index < statements.Count; ++index)
            blocks.Add(ProjectStatement(parentId + "/" + index.ToString(CultureInfo.InvariantCulture), statements[index], text));
        return blocks;
    }

    private static JsonObject ProjectStatement(string id, StatementSyntax statement, SourceText text)
    {
        var span = text.Lines.GetLinePositionSpan(statement.Span);
        var description = Describe(statement);
        var bodies = new JsonArray();
        JsonArray children = [];
        foreach (var body in description.Bodies)
        {
            var bodyId = body.Key.Length == 0 ? id : id + "/" + body.Key;
            var blocks = ProjectStatements(bodyId, BodyStatements(body.Statement), text);
            if (body.Key.Length == 0) children = blocks.DeepClone().AsArray();
            bodies.Add(new JsonObject { ["key"] = body.Key, ["label"] = body.Label, ["id"] = bodyId, ["blocks"] = blocks });
        }
        return new JsonObject
        {
            ["id"] = id,
            ["templateId"] = description.TemplateId,
            ["category"] = description.Category,
            ["label"] = description.Label,
            ["code"] = statement.ToString(),
            ["words"] = TokensJson(description.Words),
            ["tokens"] = TokensJson(CodeTokens(statement, description)),
            ["slots"] = SlotsJson(description),
            ["children"] = children,
            ["bodies"] = bodies,
            ["container"] = description.Bodies.Count > 0,
            ["level"] = description.Level.Length == 0 ? "High" : description.Level,
            ["note"] = Note(statement),
            ["text"] = CopyText(text, statement),
            ["scope"] = Scope(statement, statement.Parent!),
            ["startLine"] = span.Start.Line + 1,
            ["endLine"] = span.End.Line + 1,
            ["choices"] = ChoicesJson(description.TemplateId),
        };
    }

    /// <summary>
    /// The words a block can be switched to with a swap edit, its own among
    /// them. A block with two words to pick says which word each is for.
    /// </summary>
    private static JsonArray ChoicesJson(string templateId)
    {
        var choices = new JsonArray();
        foreach (var (mark, id, choice) in MarkedChoices(templateId))
        {
            var json = new JsonObject { ["templateId"] = id, ["choice"] = choice };
            if (mark > 0) json["mark"] = mark;
            choices.Add(json);
        }
        return choices;
    }

    private static JsonArray TokensJson(IEnumerable<Token> tokens)
    {
        var array = new JsonArray();
        foreach (var token in tokens)
        {
            var json = new JsonObject { ["t"] = token.Kind, ["x"] = token.Text };
            if (token.Slot >= 0) json["slot"] = token.Slot;
            array.Add(json);
        }
        return array;
    }

    private static JsonArray SlotsJson(Description description)
    {
        var slots = new JsonArray();
        foreach (var slot in description.Slots)
        {
            var json = new JsonObject
            {
                ["name"] = slot.Name,
                ["kind"] = slot.Kind.ToString(),
                ["value"] = slot.Value,
                ["editable"] = slot.Editable,
            };
            // A box whose C# is a known value reads as that value block.
            if (slot.Block is { } block)
                json["block"] = new JsonObject
                {
                    ["templateId"] = block.Id,
                    ["condition"] = block.Condition,
                    ["words"] = TokensJson(block.Words),
                    ["choices"] = new JsonArray(block.Choices.Select(choice => (JsonNode)new JsonObject
                    {
                        ["templateId"] = choice.Id, ["choice"] = choice.Choice, ["code"] = choice.Code,
                    }).ToArray()),
                    ["values"] = new JsonArray(block.Values.Select(value => (JsonNode)new JsonObject
                    {
                        ["start"] = value.Start, ["length"] = value.Length, ["kind"] = value.Kind,
                    }).ToArray()),
                };
            slots.Add(json);
        }
        return slots;
    }

    private static IReadOnlyList<StatementSyntax> BodyStatements(StatementSyntax body) =>
        body is BlockSyntax block ? block.Statements : new[] { body };

    // ─── Values ─────────────────────────────────────────────────────────────

    private static string FormatRate(string value, bool includeDelta)
    {
        var amount = FormatSlot(BlockSlotKind.Number, value);
        // An expression must stay a single factor on either side of the product.
        if (!double.TryParse(value.Trim(), NumberStyles.Float, CultureInfo.InvariantCulture, out _))
            amount = "(" + amount + ")";
        return includeDelta && amount != "0" ? amount + " * Time.Delta" : amount;
    }

    /// <summary>A box value as C#: numbers become float literals, text a string literal.</summary>
    private static string FormatSlot(BlockSlotKind kind, string value)
    {
        switch (kind)
        {
        case BlockSlotKind.Number:
            if (!double.TryParse(value.Trim(), NumberStyles.Float, CultureInfo.InvariantCulture, out var number) ||
                !double.IsFinite(number) || Math.Abs(number) > float.MaxValue)
                // Not a number: it may still be an expression such as "Speed * 2".
                return FormatSlot(BlockSlotKind.Expression, value);
            if (number == Math.Floor(number) && Math.Abs(number) < 1e9)
                return ((long)number).ToString(CultureInfo.InvariantCulture);
            var formatted = ((float)number).ToString("R", CultureInfo.InvariantCulture);
            return formatted.Contains('.') || formatted.Contains('E') ? formatted + "f" : formatted;
        case BlockSlotKind.Rate:
            return FormatRate(value, includeDelta: true);
        case BlockSlotKind.Text:
            return SymbolDisplay.FormatLiteral(value, quote: true);
        case BlockSlotKind.Toggle:
            return value switch
            {
                "true" => "true",
                "false" => "false",
                _ => throw new BlockEditException("Blocks.InvalidValue", $"'{value}' is not true or false."),
            };
        case BlockSlotKind.Color:
            return ColorNames.Contains(value) ? value :
                throw new BlockEditException("Blocks.InvalidValue", $"'{value}' is not a color name.");
        case BlockSlotKind.Expression:
        {
            var trimmed = value.Trim();
            if (trimmed.Length == 0)
                throw new BlockEditException("Blocks.InvalidValue", "Type a value.");
            var expression = SyntaxFactory.ParseExpression(trimmed);
            if (expression.FullSpan.Length != trimmed.Length || expression.ContainsDiagnostics ||
                expression.ContainsDirectives || trimmed.Contains('\n'))
                throw new BlockEditException("Blocks.InvalidValue", $"'{trimmed}' is not a C# value.");
            return trimmed;
        }
        case BlockSlotKind.Variable:
        case BlockSlotKind.Name:
        {
            var trimmed = value.Trim();
            var expression = SyntaxFactory.ParseExpression(trimmed);
            var plainName = expression is IdentifierNameSyntax ||
                kind == BlockSlotKind.Variable && expression is MemberAccessExpressionSyntax access &&
                access.DescendantNodesAndSelf().All(node => node is MemberAccessExpressionSyntax or IdentifierNameSyntax or ThisExpressionSyntax);
            if (trimmed.Length == 0 || expression.FullSpan.Length != trimmed.Length || expression.ContainsDiagnostics || !plainName)
                throw new BlockEditException("Blocks.InvalidValue", $"'{trimmed}' is not a variable name.");
            return trimmed;
        }
        default:
            throw new BlockEditException("Blocks.InvalidValue", "Unknown value kind.");
        }
    }

    // ─── Edits ──────────────────────────────────────────────────────────────

    /// <summary>
    /// Applies one block operation and returns the new C#. Operations:
    /// <c>setSlot</c> (blockId, slot, value), <c>insert</c> (parentId, index,
    /// templateId, optional values), <c>delete</c> (blockId), <c>move</c>
    /// (blockId, parentId, index counted after the block is taken out),
    /// <c>addEvent</c> (typeName, event), <c>addVariable</c> (typeName,
    /// name, valueKind), <c>addGameNumber</c> (typeName, name, value: a
    /// game number set when the game starts), <c>addFunction</c> (typeName, name),
    /// <c>duplicate</c> (blockId), <c>wrap</c> (blockId, templateId of a
    /// container such as control.if, optional values), <c>unwrap</c>
    /// (blockId of a container), <c>rename</c> (blockId of a field or a
    /// let block, name), <c>extract</c> (blockId, name), <c>setNote</c>
    /// (blockId, value: the // lines above the block; empty removes them),
    /// <c>paste</c> (parentId, index, value: whole C# statements, such
    /// as a block's copied text) and <c>swap</c> (blockId, templateId of
    /// another block of its family, such as held for pressed). A parent is an event id such as <c>Door/OnUpdate</c>,
    /// a container block id (its first body) or a container id followed by
    /// <c>/e</c> (an if's else). A field is <c>Door/@fields/Speed</c>.
    /// With a semantic model of <paramref name="source"/>, library and
    /// function blocks can be inserted and edited, and rename is possible.
    /// </summary>
    public static string Apply(string source, JsonObject operation, SemanticModel? model = null,
        Func<ISymbol, bool>? hidden = null)
    {
        using var scope = Enter(model is not null && model.SyntaxTree.GetRoot().ToFullString() == source ? model : null,
            hidden);
        var kind = operation["kind"]?.GetValue<string>() ?? "";
        if (ApplyLoose(source, kind, operation) is { } loose) return loose;
        return kind switch
        {
            "setSlot" => SetSlot(source, Required(operation, "blockId"),
                operation["slot"]?.GetValue<int>() ?? -1,
                // Empty is a value too (empty text); each slot kind decides whether it accepts it.
                operation["value"]?.GetValue<string>() ??
                    throw new BlockEditException("Blocks.InvalidOperation", "The block operation needs 'value'.")),
            "insert" => InsertTemplate(source, Required(operation, "parentId"), TargetIndex(operation),
                Template(Required(operation, "templateId")), Values(operation)),
            "delete" => DeleteBlock(source, Required(operation, "blockId")),
            "move" => Move(source, Required(operation, "blockId"), Required(operation, "parentId"), TargetIndex(operation)),
            "addEvent" => AddEvent(source, Required(operation, "typeName"), Required(operation, "event")),
            "addVariable" => AddVariable(source, Required(operation, "typeName"), Required(operation, "name"),
                operation["valueKind"]?.GetValue<string>() ?? "Number"),
            "addFunction" => AddFunction(source, Required(operation, "typeName"), Required(operation, "name")),
            "addGameNumber" => AddGameNumber(source, Required(operation, "typeName"), Required(operation, "name"),
                operation["value"]?.GetValue<string>() ?? "0"),
            "duplicate" => Duplicate(source, Required(operation, "blockId")),
            "wrap" => Wrap(source, Required(operation, "blockId"), Template(Required(operation, "templateId")),
                Values(operation)),
            "unwrap" => Unwrap(source, Required(operation, "blockId")),
            "rename" => Rename(source, Required(operation, "blockId"), Required(operation, "name")),
            "extract" => Extract(source, Required(operation, "blockId"), Required(operation, "name")),
            "setNote" => SetNote(source, Required(operation, "blockId"), operation["value"]?.GetValue<string>() ?? ""),
            "paste" => Paste(source, Required(operation, "parentId"), TargetIndex(operation), Required(operation, "value")),
            "swap" => Swap(source, Required(operation, "blockId"), Template(Required(operation, "templateId"))),
            _ => throw new BlockEditException("Blocks.UnknownOperation", $"Unknown block operation '{kind}'."),
        };
    }

    private static string Required(JsonObject operation, string name) =>
        operation[name]?.GetValue<string>() is { Length: > 0 } value ? value :
        throw new BlockEditException("Blocks.InvalidOperation", $"The block operation needs '{name}'.");

    private static int TargetIndex(JsonObject operation) => operation["index"]?.GetValue<int>() ?? int.MaxValue;

    private static string?[] Values(JsonObject operation) =>
        operation["values"] is JsonArray values ? values.Select(item => item?.GetValue<string>()).ToArray() : [];

    private static BlockTemplate Template(string id) => AllTemplates.FirstOrDefault(item => item.Id == id) ??
        throw new BlockEditException("Blocks.UnknownTemplate", $"There is no block '{id}'.");

    private static string StatementCode(BlockTemplate template, IReadOnlyList<string> values) =>
        string.Format(CultureInfo.InvariantCulture, template.Code, values.Cast<object>().ToArray());

    /// <summary>
    /// The syntax of <paramref name="source"/>: the analysed tree when it is
    /// that exact text, so its semantic model applies, otherwise a fresh parse.
    /// </summary>
    private static SyntaxNode Parse(string source) =>
        current is { Model: { } model } context && context.Source == source
            ? model.SyntaxTree.GetRoot()
            : CSharpSyntaxTree.ParseText(source, new CSharpParseOptions(LanguageVersion.Latest)).GetRoot();

    private static string SetSlot(string source, string blockId, int slot, string value)
    {
        var root = Parse(source);
        Description description;
        if (FieldId(blockId) is { } field)
        {
            var (_, variable) = FindField(root, field.Type, field.Name);
            description = new Description();
            if (variable.Initializer is null)
                throw new BlockEditException("Blocks.InvalidSlot", $"{field.Name} has no starting value to change.");
            AddSlot(description, "value", BlockSlotKind.Number, variable.Initializer.Value);
        }
        else
        {
            description = Describe(FindStatement(root, blockId));
        }
        if (slot < 0 || slot >= description.Slots.Count)
            throw new BlockEditException("Blocks.InvalidSlot", $"Block '{blockId}' has no value {slot}.");
        var target = description.Slots[slot];
        if (!target.Editable)
            throw new BlockEditException("Blocks.ReadOnlySlot", "This value can only be changed in C#.");
        // Only a bare zero needs a new delta factor. Existing rates target the number.
        var replacement = target.Kind == BlockSlotKind.Rate
            ? FormatRate(value, includeDelta: target.Node == target.EditTarget)
            : Grouped(target.EditTarget, FormatSlot(target.Kind, value));
        if (target.Kind == BlockSlotKind.Rate && target.EditTarget is PrefixUnaryExpressionSyntax minus)
        {
            // The sign belongs to the value, but a comment between it and the literal does not.
            var trivia = source[minus.OperatorToken.Span.End..minus.Operand.SpanStart];
            replacement = replacement.Insert(replacement.StartsWith('-') ? 1 : 0, trivia);
        }
        return source.Remove(target.EditTarget.SpanStart, target.EditTarget.Span.Length)
            .Insert(target.EditTarget.SpanStart, replacement);
    }

    /// <summary>
    /// The value in brackets when it goes inside a bigger value and is not
    /// a single name, number, text or call, so it keeps its meaning.
    /// </summary>
    private static string Grouped(SyntaxNode place, string value)
    {
        var inside = place.Parent is BinaryExpressionSyntax or PrefixUnaryExpressionSyntax or PostfixUnaryExpressionSyntax ||
            place.Parent is MemberAccessExpressionSyntax access && access.Expression == place ||
            place.Parent is ElementAccessExpressionSyntax element && element.Expression == place;
        if (!inside) return value;
        var parsed = SyntaxFactory.ParseExpression(value);
        return parsed is IdentifierNameSyntax or LiteralExpressionSyntax or InvocationExpressionSyntax or
            MemberAccessExpressionSyntax or ParenthesizedExpressionSyntax or ElementAccessExpressionSyntax or
            ThisExpressionSyntax
            ? value : "(" + value + ")";
    }

    private static string InsertTemplate(string source, string parentId, int index, BlockTemplate template,
        IReadOnlyList<string?> overrides)
    {
        RequireOwner(template, parentId);
        return Insert(source, parentId, index, StatementCode(template, TemplateValues(Parse(source), parentId, template, overrides)));
    }

    /// <summary>A behavior's function can only be called from inside that behavior or one that derives from it.</summary>
    private static void RequireOwner(BlockTemplate template, string parentId)
    {
        var owner = parentId.Split('/')[0];
        if (template.OwnerType.Length > 0 && owner != template.OwnerType && !DerivesFrom(owner, template.OwnerType))
            throw new BlockEditException("Blocks.WrongBehavior",
                $"This block runs a function of {template.OwnerType}; it can only go inside {template.OwnerType}.");
    }

    private static string[] TemplateValues(SyntaxNode root, string parentId, BlockTemplate template,
        IReadOnlyList<string?> overrides)
    {
        var values = new string[template.Slots.Length];
        for (var slot = 0; slot < template.Slots.Length; ++slot)
        {
            var definition = template.Slots[slot];
            var given = slot < overrides.Count ? overrides[slot] : null;
            values[slot] = definition.Kind switch
            {
                BlockSlotKind.Name => FormatSlot(BlockSlotKind.Name, given ?? UniqueLocalName(root, parentId, definition.Default)),
                BlockSlotKind.Variable => FormatSlot(BlockSlotKind.Variable,
                    given ?? DefaultVariable(root, parentId, definition.Default == ListDefault)),
                _ => FormatSlot(definition.Kind, given ?? definition.Default),
            };
        }
        return values;
    }

    private static string UniqueLocalName(SyntaxNode root, string parentId, string wanted)
    {
        var method = FindMethod(root, parentId);
        var taken = method.DescendantNodes().OfType<VariableDeclaratorSyntax>().Select(item => item.Identifier.Text)
            .Concat(method.ParameterList.Parameters.Select(item => item.Identifier.Text)).ToHashSet(StringComparer.Ordinal);
        if (method.Parent is ClassDeclarationSyntax type)
            taken.UnionWith(Fields(type).Select(item => item.Variable.Identifier.Text));
        var name = wanted;
        for (var number = 2; taken.Contains(name); ++number)
            name = wanted + number.ToString(CultureInfo.InvariantCulture);
        return name;
    }

    private static string DefaultVariable(SyntaxNode root, string parentId, bool list = false)
    {
        var method = FindMethod(root, parentId);
        if (method.Parent is ClassDeclarationSyntax type &&
            Fields(type).FirstOrDefault(item => !item.Field.Modifiers.Any(SyntaxKind.ConstKeyword) &&
                                                (list ? IsList(item.Field.Declaration.Type)
                                                      : !item.Field.Modifiers.Any(SyntaxKind.ReadOnlyKeyword) &&
                                                        !IsList(item.Field.Declaration.Type))) is
            { Variable: { } variable })
            return variable.Identifier.Text;
        throw new BlockEditException("Blocks.NoVariable", list ? "Make a list first." : "Make a variable first.");
    }

    private static bool IsList(TypeSyntax type) =>
        type is GenericNameSyntax { Identifier.Text: "List" } ||
        type is QualifiedNameSyntax { Right: GenericNameSyntax { Identifier.Text: "List" } };

    private static string Insert(string source, string parentId, int index, string code)
    {
        var root = Parse(source);
        var body = FindBody(root, parentId);
        if (body is not BlockSyntax block)
            return Insert(WrapInBraces(source, body), parentId, index, code);
        var text = SourceText.From(source);
        var statements = block.Statements;
        index = Math.Clamp(index, 0, statements.Count);
        var braceLine = text.Lines.GetLineFromPosition(block.OpenBraceToken.SpanStart);
        var braceIndent = Indentation(source, braceLine.Start);
        string indent;
        int position;
        if (statements.Count > 0)
        {
            var sibling = statements[Math.Min(index, statements.Count - 1)];
            var siblingLine = text.Lines.GetLineFromPosition(sibling.SpanStart);
            if (siblingLine.LineNumber == braceLine.LineNumber)
                return Insert(SplitOneLineBody(source, block), parentId, index, code);
            indent = Indentation(source, siblingLine.Start);
            // Above the next block's note, so a note stays with its block.
            position = index < statements.Count
                ? BlockStart(source, statements[index])
                : text.Lines.GetLineFromPosition(statements[^1].Span.End).EndIncludingLineBreak;
        }
        else
        {
            indent = braceIndent + "    ";
            var closeLine = text.Lines.GetLineFromPosition(block.CloseBraceToken.SpanStart);
            if (closeLine.LineNumber == braceLine.LineNumber)
            {
                // "{ }" on one line: open it up.
                var start = block.OpenBraceToken.Span.End;
                var replaced = "\n" + Indent(code, indent) + braceIndent;
                return source.Remove(start, block.CloseBraceToken.SpanStart - start).Insert(start, replaced);
            }
            position = closeLine.Start;
        }
        var lineBreak = position > 0 && position <= source.Length && source[position - 1] != '\n' ? "\n" : "";
        return source.Insert(position, lineBreak + Indent(code, indent));
    }

    /// <summary>"{ A(); B(); }" on one line becomes one statement per line, so blocks can go between them.</summary>
    private static string SplitOneLineBody(string source, BlockSyntax block)
    {
        var text = SourceText.From(source);
        var braceIndent = Indentation(source, text.Lines.GetLineFromPosition(block.OpenBraceToken.SpanStart).Start);
        var builder = new StringBuilder("\n");
        foreach (var statement in block.Statements)
            builder.Append(Indent(statement.ToString(), braceIndent + "    "));
        builder.Append(braceIndent);
        var start = block.OpenBraceToken.Span.End;
        return source.Remove(start, block.CloseBraceToken.SpanStart - start).Insert(start, builder.ToString());
    }

    /// <summary>"if (x) A();" or "else if" gets braces, so it can hold more than one block.</summary>
    private static string WrapInBraces(string source, StatementSyntax body)
    {
        var text = SourceText.From(source);
        var owner = body.Parent is ElseClauseSyntax clause ? (SyntaxNode)clause : body.Parent!;
        var indent = Indentation(source, text.Lines.GetLineFromPosition(owner.SpanStart).Start);
        var inner = string.Join('\n', body.ToString().Split('\n').Select(line => line.TrimEnd('\r'))
            .Select((line, number) => number == 0 ? line : "    " + line));
        var wrapped = "\n" + indent + "{\n" + indent + "    " + inner + "\n" + indent + "}";
        var start = body.SpanStart;
        // Keep "if (x)" on its line; the braces start on the next one.
        var before = start;
        while (before > 0 && source[before - 1] is ' ' or '\t' or '\r' or '\n') --before;
        return source.Remove(before, body.Span.End - before).Insert(before, wrapped);
    }

    private static string Indent(string code, string indent) =>
        string.Concat(code.Split('\n').Select(line => line.TrimEnd('\r').Length == 0 ? "\n" : indent + line.TrimEnd('\r') + "\n"));

    private static string Indentation(string source, int lineStart)
    {
        var end = lineStart;
        while (end < source.Length && (source[end] == ' ' || source[end] == '\t')) ++end;
        return source[lineStart..end];
    }

    private static string DeleteBlock(string source, string blockId)
    {
        if (FieldId(blockId) is { } field)
        {
            var (declaration, variable) = FindField(Parse(source), field.Type, field.Name);
            if (declaration.Declaration.Variables.Count > 1)
                throw new BlockEditException("Blocks.Unsupported", "Declare this variable on its own line first.");
            return RemoveLines(source, declaration);
        }
        return Delete(source, blockId, out _);
    }

    private static string RemoveLines(string source, SyntaxNode node)
    {
        var text = SourceText.From(source);
        var first = text.Lines.GetLineFromPosition(node.SpanStart);
        var last = text.Lines.GetLineFromPosition(node.Span.End);
        var ownsLines = source[first.Start..node.SpanStart].All(char.IsWhiteSpace) &&
            source[node.Span.End..last.End].All(char.IsWhiteSpace);
        return ownsLines
            ? source.Remove(first.Start, last.EndIncludingLineBreak - first.Start)
            : source.Remove(node.SpanStart, node.Span.Length);
    }

    private static string Delete(string source, string blockId, out string removedCode)
    {
        var statement = FindStatement(Parse(source), blockId);
        // The only statement of "if (x) A();" or an else: leave an empty body.
        if (statement.Parent is not BlockSyntax)
        {
            removedCode = StatementText(source, statement);
            var start = statement.SpanStart;
            return source.Remove(start, statement.Span.Length).Insert(start, "{ }");
        }
        // The block's note goes with it.
        var removed = RemoveBlockLines(source, statement, out var withNote);
        removedCode = withNote ? BlockText(source, statement) : StatementText(source, statement);
        return removed;
    }

    /// <summary>A statement's C# with the indentation of its first line taken off every line.</summary>
    private static string StatementText(string source, SyntaxNode statement, string? text = null)
    {
        var lines = SourceText.From(source).Lines;
        var indent = Indentation(source, lines.GetLineFromPosition(statement.SpanStart).Start);
        return string.Join('\n', (text ?? statement.ToString()).Split('\n')
            .Select(line => line.TrimEnd('\r'))
            .Select((line, index) => index == 0 ? line : line.StartsWith(indent, StringComparison.Ordinal) ? line[indent.Length..] : line.TrimStart()));
    }

    private static string Move(string source, string blockId, string parentId, int index)
    {
        if (parentId == blockId || parentId.StartsWith(blockId + "/", StringComparison.Ordinal))
            throw new BlockEditException("Blocks.InvalidMove", "A block cannot move inside itself.");
        // Taking the block out shifts the ids of later siblings in the same body.
        var removed = Delete(source, blockId, out var code);
        return Insert(removed, ShiftAfterRemoval(parentId, blockId), index, code);
    }

    private static string ShiftAfterRemoval(string id, string removedId)
    {
        var cut = removedId.LastIndexOf('/');
        var removedParent = removedId[..cut] + "/";
        var removedIndex = int.Parse(removedId[(cut + 1)..], CultureInfo.InvariantCulture);
        if (!id.StartsWith(removedParent, StringComparison.Ordinal)) return id;
        var rest = id[removedParent.Length..];
        var slash = rest.IndexOf('/');
        var head = slash < 0 ? rest : rest[..slash];
        if (!int.TryParse(head, NumberStyles.None, CultureInfo.InvariantCulture, out var index) || index <= removedIndex)
            return id;
        return removedParent + (index - 1).ToString(CultureInfo.InvariantCulture) + (slash < 0 ? "" : rest[slash..]);
    }

    private static string AddEvent(string source, string typeName, string eventName)
    {
        var root = Parse(source);
        var type = BehaviorType(root, typeName);
        if (FindEventMethod(type, eventName) is not null)
            throw new BlockEditException("Blocks.EventExists", $"{typeName} already has {eventName}.");
        var signature = EventMethods.FirstOrDefault(item => item.Method == eventName).Signature ??
            throw new BlockEditException("Blocks.UnknownEvent", $"There is no event '{eventName}'.");
        return InsertMember(source, type, $"{signature}\n{{\n}}", atStart: false);
    }

    private static string AddVariable(string source, string typeName, string name, string valueKind)
    {
        var root = Parse(source);
        var type = BehaviorType(root, typeName);
        name = FormatSlot(BlockSlotKind.Name, name);
        if (Fields(type).Any(item => item.Variable.Identifier.Text == name) ||
            type.Members.OfType<MethodDeclarationSyntax>().Any(item => item.Identifier.Text == name))
            throw new BlockEditException("Blocks.NameTaken", $"{typeName} already has '{name}'.");
        var declaration = valueKind switch
        {
            "Number" => $"private float {name} = 0;",
            "Text" => $"private string {name} = \"\";",
            "Toggle" => $"private bool {name} = false;",
            "NumberList" => $"private readonly List<float> {name} = new();",
            "TextList" => $"private readonly List<string> {name} = new();",
            _ => throw new BlockEditException("Blocks.InvalidValue", $"'{valueKind}' is not a variable kind."),
        };
        return InsertMember(source, type, declaration, atStart: true);
    }

    private static string InsertMember(string source, ClassDeclarationSyntax type, string member, bool atStart)
    {
        var text = SourceText.From(source);
        var openLine = text.Lines.GetLineFromPosition(type.OpenBraceToken.SpanStart);
        var closeLine = text.Lines.GetLineFromPosition(type.CloseBraceToken.SpanStart);
        if (closeLine.LineNumber == openLine.LineNumber)
            throw new BlockEditException("Blocks.Unsupported", "Put the class braces on their own lines first.");
        var memberIndent = Indentation(source, text.Lines.GetLineFromPosition(type.SpanStart).Start) + "    ";
        if (atStart)
        {
            var lastField = type.Members.OfType<FieldDeclarationSyntax>().LastOrDefault();
            var position = lastField is null
                ? openLine.EndIncludingLineBreak
                : text.Lines.GetLineFromPosition(lastField.Span.End).EndIncludingLineBreak;
            var gap = lastField is null && type.Members.Count > 0 ? "\n" : "";
            return source.Insert(position, Indent(member, memberIndent) + gap);
        }
        var separator = type.Members.Count > 0 ? "\n" : "";
        return source.Insert(closeLine.Start, separator + Indent(member, memberIndent));
    }

    // ─── Ids ────────────────────────────────────────────────────────────────

    private static (string Type, string Name)? FieldId(string id)
    {
        var parts = id.Split('/');
        return parts.Length == 3 && parts[1] == FieldsSegment ? (parts[0], parts[2]) : null;
    }

    private static (FieldDeclarationSyntax, VariableDeclaratorSyntax) FindField(SyntaxNode root, string typeName, string name)
    {
        var type = BehaviorType(root, typeName);
        foreach (var item in Fields(type))
            if (item.Variable.Identifier.Text == name) return item;
        throw new BlockEditException("Blocks.UnknownBlock", $"There is no variable '{name}'.");
    }

    private static ClassDeclarationSyntax BehaviorType(SyntaxNode root, string name) =>
        root.DescendantNodes().OfType<ClassDeclarationSyntax>()
            .FirstOrDefault(type => type.Identifier.Text == name && IsBehavior(type)) ??
        throw new BlockEditException("Blocks.UnknownBehavior", $"There is no behavior '{name}'.");

    private static MethodDeclarationSyntax? FindEventMethod(ClassDeclarationSyntax type, string name) =>
        type.Members.OfType<MethodDeclarationSyntax>().FirstOrDefault(method =>
            method.Identifier.Text == name && method.Modifiers.Any(SyntaxKind.OverrideKeyword));

    private static string? ActionId(MethodDeclarationSyntax method) =>
        method.AttributeLists.SelectMany(list => list.Attributes)
            .Where(attribute => attribute.Name.ToString() is "SagaAction" or "SagaActionAttribute")
            .Select(attribute => attribute.ArgumentList?.Arguments.FirstOrDefault()?.Expression)
            .OfType<LiteralExpressionSyntax>().Select(literal => literal.Token.ValueText).FirstOrDefault();

    private static MethodDeclarationSyntax FindMethod(SyntaxNode root, string id)
    {
        var parts = id.Split('/');
        if (parts.Length < 2) throw new BlockEditException("Blocks.UnknownBlock", $"There is no block '{id}'.");
        var type = BehaviorType(root, parts[0]);
        var methods = type.Members.OfType<MethodDeclarationSyntax>().Where(item => item.Identifier.Text == parts[1]).ToList();
        var method = methods.FirstOrDefault(item => item.Modifiers.Any(SyntaxKind.OverrideKeyword)) ??
            (methods.Count == 1 ? methods[0] : null);
        return method is { Body: not null } ? method :
            throw new BlockEditException("Blocks.UnknownBlock", $"There is no event '{parts[0]}/{parts[1]}'.");
    }

    /// <summary>The body a parent id names: an event, a container's first body, or "/e" for its else.</summary>
    private static StatementSyntax FindBody(SyntaxNode root, string parentId)
    {
        StatementSyntax body = FindMethod(root, parentId).Body!;
        var parts = parentId.Split('/');
        for (var position = 2; position < parts.Length; ++position)
        {
            var statements = BodyStatements(body);
            if (!int.TryParse(parts[position], NumberStyles.None, CultureInfo.InvariantCulture, out var index) ||
                index >= statements.Count)
                throw new BlockEditException("Blocks.UnknownBlock", $"There is no block '{parentId}'.");
            var bodies = Describe(statements[index]).Bodies;
            var key = position + 1 < parts.Length && parts[position + 1] == ElseSegment ? ElseSegment : "";
            if (key.Length > 0) ++position;
            body = bodies.FirstOrDefault(item => item.Key == key)?.Statement ??
                throw new BlockEditException("Blocks.NotAContainer", "Blocks can only go inside a container block.");
        }
        return body;
    }

    private static StatementSyntax FindStatement(SyntaxNode root, string blockId)
    {
        var cut = blockId.LastIndexOf('/');
        if (cut < 0) throw new BlockEditException("Blocks.UnknownBlock", $"There is no block '{blockId}'.");
        var statements = BodyStatements(FindBody(root, blockId[..cut]));
        if (!int.TryParse(blockId[(cut + 1)..], NumberStyles.None, CultureInfo.InvariantCulture, out var index) ||
            index >= statements.Count)
            throw new BlockEditException("Blocks.UnknownBlock", $"There is no block '{blockId}'.");
        return statements[index];
    }
}
