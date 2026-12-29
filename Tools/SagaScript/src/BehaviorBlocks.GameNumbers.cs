// SPDX-License-Identifier: MPL-2.0
// BehaviorBlocks.GameNumbers.cs
// Game numbers: the values every behavior and every player shares.
//
// A game number has no declaration; its name is text in a call such as
// Shared.Set("score", 0). The blocks list the names a behavior uses, and a
// new one is made by setting it when the game starts, usually in the Game
// object's GameRules, which runs once on the server.

using System.Text.Json.Nodes;
using Microsoft.CodeAnalysis;
using Microsoft.CodeAnalysis.CSharp.Syntax;

namespace SagaScript;

internal static partial class BehaviorBlocks
{
    private static readonly string[] GameNumberCalls =
        ["Shared.Get", "Shared.Set", "Shared.Change", "Shared.AtLeast", "TryAwardNearestPlayer"];

    /// <summary>The game numbers a behavior reads or changes, by name, in the order they first appear.</summary>
    private static JsonArray ProjectGameNumbers(ClassDeclarationSyntax type)
    {
        var names = new JsonArray();
        var seen = new HashSet<string>(StringComparer.Ordinal);
        foreach (var name in GameNumberNames(type))
            if (seen.Add(name)) names.Add(name);
        return names;
    }

    private static IEnumerable<string> GameNumberNames(SyntaxNode scope, string[]? calls = null) =>
        scope.DescendantNodes().OfType<InvocationExpressionSyntax>()
            .Where(call => (calls ?? GameNumberCalls).Contains(call.Expression.ToString()))
            .Select(call => call.ArgumentList.Arguments.FirstOrDefault()?.Expression)
            .OfType<LiteralExpressionSyntax>()
            .Select(literal => literal.Token.ValueText)
            .Where(name => name.Length > 0);

    /// <summary>
    /// Makes a game number: a block in "when the game starts" gives it its
    /// first value. The event is added when the behavior has none.
    /// </summary>
    private static string AddGameNumber(string source, string typeName, string name, string value)
    {
        name = name.Trim();
        if (name.Length == 0)
            throw new BlockEditException("Blocks.InvalidValue", "Type a name for the game number.");
        var type = BehaviorType(Parse(source), typeName);
        if (FindEventMethod(type, "OnStart") is null)
        {
            source = AddEvent(source, typeName, "OnStart");
            type = BehaviorType(Parse(source), typeName);
        }
        var start = FindEventMethod(type, "OnStart")!;
        if (GameNumberNames(start, ["Shared.Set"]).Contains(name, StringComparer.Ordinal))
            throw new BlockEditException("Blocks.NameTaken", $"The game already has '{name}'.");
        return InsertTemplate(source, typeName + "/OnStart", int.MaxValue, Template("variable.shared-set"),
            [name, value.Length > 0 ? value : "0"]);
    }
}
