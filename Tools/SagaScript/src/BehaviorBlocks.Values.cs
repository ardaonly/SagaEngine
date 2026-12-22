// SPDX-License-Identifier: MPL-2.0
// BehaviorBlocks.Values.cs
// Value blocks: a value box whose C# is a known value, such as
// Self.Position.Y or MathF.Floor(score), shows that value as a small block
// ("my height position", "round score down") instead of its C#. A condition,
// such as Input.IsPressed("Jump"), shows as a condition block. The C# in the
// box is still the source of truth: the block is how it reads, and editing
// the box edits that C#.

using System.Globalization;
using Microsoft.CodeAnalysis.CSharp;
using Microsoft.CodeAnalysis.CSharp.Syntax;

namespace SagaScript;

internal static partial class BehaviorBlocks
{
    /// <summary>One value block: its words, with {name} for each value inside it, and the C# it stands for.</summary>
    private sealed record ValueTemplate(string Id, string Category, string Label, string Code, bool Condition = false);

    private static readonly ValueTemplate[] ValueTemplates =
    [
        new("value.my-y", Detect, "my height position", "Self.Position.Y"),
        new("value.my-x", Detect, "my side position", "Self.Position.X"),
        new("value.my-z", Detect, "my depth position", "Self.Position.Z"),
        new("value.distance", Detect, "distance to {target}", "DistanceTo({0})"),
        new("value.game-time", Detect, "the game time", "Time.Elapsed"),
        new("value.frame", Detect, "the frame number", "Time.Frame"),
        new("value.input", Detect, "how far {action} is pushed", "Input.Value({0})"),
        new("value.random", MathCategory, "a random number from {min} to {max}", "Random.Range({0}, {1})"),
        new("value.round", MathCategory, "{value} rounded off", "MathF.Round({0})"),
        new("value.floor", MathCategory, "{value} rounded down", "MathF.Floor({0})"),
        new("value.ceiling", MathCategory, "{value} rounded up", "MathF.Ceiling({0})"),
        new("value.absolute", MathCategory, "{value} without its sign", "MathF.Abs({0})"),
        new("value.square-root", MathCategory, "the square root of {value}", "MathF.Sqrt({0})"),
        new("value.smaller", MathCategory, "the smaller of {a} and {b}", "MathF.Min({0}, {1})"),
        new("value.larger", MathCategory, "the larger of {a} and {b}", "MathF.Max({0}, {1})"),
        new("value.shared", Variables, "shared {name}", "Shared.Get({0})"),
        new("value.pressed", Control, "{action} is pressed", "Input.IsPressed({0})", Condition: true),
        new("value.held", Control, "{action} is held", "Input.IsHeld({0})", Condition: true),
        new("value.released", Control, "{action} is released", "Input.IsReleased({0})", Condition: true),
        new("value.near", Control, "near {target} within {meters} meters", "IsNear({0}, {1})", Condition: true),
        new("value.touching", Control, "touching {target}", "IsTouching({0})", Condition: true),
        new("value.shown", Detect, "I am shown", "Self.Visible", Condition: true),
        new("value.exists", Detect, "{target} is in the game", "World.Find({0}).Exists", Condition: true),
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

    private static int HoleCount(string label) => SplitLabel(label).Count(part => part.StartsWith('{'));

    /// <summary>A value box's C# as a value block, or null when it is not one of them.</summary>
    private static (string Id, bool Condition, List<Token> Words)? DescribeValue(ExpressionSyntax node)
    {
        var bare = node;
        while (bare is ParenthesizedExpressionSyntax inner) bare = inner.Expression;
        foreach (var template in ValueTemplates)
        {
            var values = new ExpressionSyntax?[HoleCount(template.Label)];
            if (!SameShape(ValueTree(template), bare, values, []) || values.Any(value => value is null)) continue;
            var words = new List<Token>();
            var index = 0;
            foreach (var part in SplitLabel(template.Label))
            {
                if (!part.StartsWith('{')) { words.Add(new Token("w", part)); continue; }
                var value = values[index++]!;
                // A value inside shows plainly: a number or text as it reads, anything else as its C#.
                var shown = PlainValue(BlockSlotKind.Text, value).Value ?? PlainValue(BlockSlotKind.Number, value).Value ??
                    value.ToString();
                words.Add(new Token("value", shown));
            }
            return (template.Id, template.Condition, words);
        }
        return null;
    }
}
