// SPDX-License-Identifier: MPL-2.0
// BehaviorBlocks.Values.cs
// Value blocks: a value box whose C# is a known value, such as
// Self.Position.Y or MathF.Floor(score), shows that value as a small block
// ("my height position", "score rounded down") instead of its C#. A condition,
// such as Input.IsPressed("Jump"), shows as a condition block. The C# in the
// box is still the source of truth: the block is how it reads, and editing
// the box edits that C#.

using System.Globalization;
using System.Text.Json.Nodes;
using Microsoft.CodeAnalysis.CSharp;
using Microsoft.CodeAnalysis.CSharp.Syntax;

namespace SagaScript;

internal static partial class BehaviorBlocks
{
    /// <summary>One value block: its words, with {name} for each value inside it, and the C# it stands for.</summary>
    private sealed record ValueTemplate(string Id, string Category, string Label, string Code, bool Condition = false)
    {
        /// <summary>The values it starts with when it is put in a box, as C#, one per {name} of the label.</summary>
        public string[] Defaults { get; init; } = [];
    }

    private static readonly ValueTemplate[] ValueTemplates =
    [
        new("value.my-y", Detect, "my {~} position", "Self.Position.Y"),
        new("value.my-x", Detect, "my {~} position", "Self.Position.X"),
        new("value.my-z", Detect, "my {~} position", "Self.Position.Z"),
        new("value.distance", Detect, "distance to {target}", "DistanceTo({0})") { Defaults = ["\"Player\""] },
        new("value.game-time", Detect, "the game time", "Time.Elapsed"),
        new("value.microphone-level", Detect, "microphone level in percent", "Microphone.Level"),
        new("value.window-x", Detect, "window {window} desktop x", "Windows.X({0})") { Defaults = ["1"] },
        new("value.window-y", Detect, "window {window} desktop y", "Windows.Y({0})") { Defaults = ["1"] },
        new("value.window-width", Detect, "window {window} width", "Windows.Width({0})") { Defaults = ["1"] },
        new("value.window-height", Detect, "window {window} height", "Windows.Height({0})") { Defaults = ["1"] },
        new("value.window-opacity", Detect, "window {window} opacity", "Windows.Opacity({0})") { Defaults = ["1"] },
        new("value.webcam-motion", Detect, "webcam motion in percent", "Webcam.Motion"),
        new("value.webcam-brightness", Detect, "webcam brightness in percent", "Webcam.Brightness"),
        new("value.frame", Detect, "the frame number", "Time.Frame"),
        new("value.input", Detect, "how far {action} is pushed", "Input.Value({0})") { Defaults = ["\"Throttle\""] },
        new("value.random", MathCategory, "a random number from {min} to {max}", "Random.Range({0}, {1})") { Defaults = ["1", "10"] },
        new("value.round", MathCategory, "{value} rounded {~}", "MathF.Round({0})") { Defaults = ["2.5f"] },
        new("value.floor", MathCategory, "{value} rounded {~}", "MathF.Floor({0})") { Defaults = ["2.5f"] },
        new("value.ceiling", MathCategory, "{value} rounded {~}", "MathF.Ceiling({0})") { Defaults = ["2.5f"] },
        new("value.absolute", MathCategory, "{value} without its sign", "MathF.Abs({0})") { Defaults = ["-3"] },
        new("value.square-root", MathCategory, "the square root of {value}", "MathF.Sqrt({0})") { Defaults = ["16"] },
        new("value.smaller", MathCategory, "the {~} of {a} and {b}", "MathF.Min({0}, {1})") { Defaults = ["1", "2"] },
        new("value.larger", MathCategory, "the {~} of {a} and {b}", "MathF.Max({0}, {1})") { Defaults = ["1", "2"] },
        new("value.shared", Variables, "game number {name}", "Shared.Get({0})") { Defaults = ["\"score\""] },
        new("value.pressed", Control, "{action} is {~}", "Input.IsPressed({0})", Condition: true) { Defaults = ["\"Jump\""] },
        new("value.held", Control, "{action} is {~}", "Input.IsHeld({0})", Condition: true) { Defaults = ["\"Jump\""] },
        new("value.released", Control, "{action} is {~}", "Input.IsReleased({0})", Condition: true) { Defaults = ["\"Jump\""] },
        new("value.near", Control, "near {target} within {meters} meters", "IsNear({0}, {1})", Condition: true) { Defaults = ["\"Player\"", "3"] },
        new("value.touching", Control, "touching {target}", "IsTouching({0})", Condition: true) { Defaults = ["\"Coin\""] },
        new("value.shown", Detect, "I am shown", "Self.Visible", Condition: true),
        new("value.exists", Detect, "{target} is in the game", "World.Find({0}).Exists", Condition: true) { Defaults = ["\"Coin\""] },
    ];

    /// <summary>One value block for one job: the words that pick between value blocks that differ by one word.</summary>
    private static readonly (string Id, string Choice)[][] ValueFamilies =
    [
        [("value.my-y", "height"), ("value.my-x", "side"), ("value.my-z", "depth")],
        [("value.round", "off"), ("value.floor", "down"), ("value.ceiling", "up")],
        [("value.smaller", "smaller"), ("value.larger", "larger")],
        [("value.pressed", "pressed"), ("value.held", "held"), ("value.released", "released")],
    ];

    /// <summary>Each value block's C# parsed once, with its values as named holes.</summary>
    private static readonly Dictionary<string, ExpressionSyntax> ValueTrees = new(StringComparer.Ordinal);

    private static ExpressionSyntax ValueTree(ValueTemplate template)
    {
        lock (ValueTrees)
        {
            if (!ValueTrees.TryGetValue(template.Id, out var tree))
            {
                var holes = Enumerable.Range(0, HoleCount(template.Label))
                    .Select(index => (object)(PatternSlot + index.ToString(CultureInfo.InvariantCulture))).ToArray();
                tree = SyntaxFactory.ParseExpression(string.Format(CultureInfo.InvariantCulture, template.Code, holes));
                ValueTrees[template.Id] = tree;
            }
            return tree;
        }
    }

    private static int HoleCount(string label) =>
        SplitLabel(label).Count(part => part.StartsWith('{') && part != ChoiceMark);

    /// <summary>
    /// The value blocks a box can take, each with the C# it writes when it is
    /// chosen and its words; the editor offers them on a value box.
    /// </summary>
    private static JsonArray ValuesJson()
    {
        var values = new JsonArray();
        foreach (var template in ValueTemplates)
        {
            if (template.Id.StartsWith("value.window-", StringComparison.Ordinal) &&
                !AllTemplates.Any(block => block.Target == "Windows.Open")) continue;
            if (template.Id is "value.webcam-motion" or "value.webcam-brightness" &&
                !AllTemplates.Any(block => block.Target == "Webcam.Enable")) continue;
            if (template.Id == "value.microphone-level" &&
                !AllTemplates.Any(block => block.Target == "Microphone.Enable")) continue;
            var code = string.Format(CultureInfo.InvariantCulture, template.Code, template.Defaults.Cast<object>().ToArray());
            var words = DescribeValue(SyntaxFactory.ParseExpression(code))?.Words ?? [new Token("w", template.Label)];
            values.Add(new JsonObject
            {
                ["templateId"] = template.Id,
                ["category"] = template.Category,
                ["label"] = template.Label,
                ["code"] = code,
                ["condition"] = template.Condition,
                ["words"] = TokensJson(words),
            });
        }
        return values;
    }

    /// <summary>A value box's C# as a value block, or null when it is not one of them.</summary>
    private static ValueBlock? DescribeValue(ExpressionSyntax node)
    {
        var bare = node;
        while (bare is ParenthesizedExpressionSyntax inner) bare = inner.Expression;
        foreach (var template in ValueTemplates)
        {
            var values = new ExpressionSyntax?[HoleCount(template.Label)];
            if (!SameShape(ValueTree(template), bare, values, []) || values.Any(value => value is null)) continue;
            var words = new List<Token>();
            var inner = new List<(int Start, int Length, string Kind)>();
            var index = 0;
            var family = ValueFamilies.FirstOrDefault(members => members.Any(member => member.Id == template.Id));
            foreach (var part in SplitLabel(template.Label))
            {
                if (part == ChoiceMark)
                {
                    words.Add(new Token("choice", family?.First(member => member.Id == template.Id).Choice ?? ""));
                    continue;
                }
                if (!part.StartsWith('{')) { words.Add(new Token("w", part)); continue; }
                var value = values[index++]!;
                // A value inside shows plainly: a number or text as it reads, anything else as its C#.
                var text = PlainValue(BlockSlotKind.Text, value).Value;
                var number = text is null ? PlainValue(BlockSlotKind.Number, value).Value : null;
                words.Add(new Token("value", text ?? number ?? value.ToString()));
                // Where it is in the box's C#, so the editor can change it alone.
                inner.Add((value.SpanStart - node.SpanStart, value.Span.Length,
                    text is not null ? "Text" : number is not null ? "Number" : "Expression"));
            }
            // Each other word of its family, with the C# it writes: the same values in the other call.
            var choices = new List<(string Id, string Choice, string Code)>();
            foreach (var (id, choice) in family ?? [])
            {
                var member = ValueTemplates.First(item => item.Id == id);
                choices.Add((id, choice, string.Format(CultureInfo.InvariantCulture, member.Code,
                    values.Select(value => (object)value!.ToString()).ToArray())));
            }
            return new ValueBlock(template.Id, template.Condition, words, choices) { Values = inner };
        }
        return null;
    }

    /// <summary>A value box's value block: its words, and the words of its family with the C# each writes.</summary>
    private sealed record ValueBlock(string Id, bool Condition, List<Token> Words,
        List<(string Id, string Choice, string Code)> Choices)
    {
        /// <summary>Each value inside, in order: where it is in the box's C# and whether it is text, a number or other C#.</summary>
        public List<(int Start, int Length, string Kind)> Values { get; init; } = [];
    }
}
