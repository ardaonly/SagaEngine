// SPDX-License-Identifier: MPL-2.0
// BehaviorBlocks.Context.cs
// What a projection or an edit knows besides the C# text: the semantic model
// of the exact text, the blocks libraries offer and the classes that are
// behaviors.

using System.Text.Json.Nodes;
using Microsoft.CodeAnalysis;
using Microsoft.CodeAnalysis.CSharp;
using Microsoft.CodeAnalysis.CSharp.Syntax;

namespace SagaScript;

internal static partial class BehaviorBlocks
{
    // ─── Library blocks ─────────────────────────────────────────────────────

    /// <summary>
    /// What one projection or edit knows besides the C# text: the library and
    /// function blocks found in the compilation, and the semantic model of
    /// the exact text the request carried. Set for the length of one
    /// synchronous call.
    /// </summary>
    private sealed class Context
    {
        public IReadOnlyList<BlockTemplate> Library = [];
        public JsonArray Diagnostics = [];
        public SemanticModel? Model;
        public string Source = "";
        public HashSet<string> Behaviors = new(StringComparer.Ordinal);
    }

    [ThreadStatic] private static Context? current;

    private static IEnumerable<BlockTemplate> AllTemplates =>
        current is { Library.Count: > 0 } context ? Palette.Concat(context.Library) : Palette;

    private sealed class ContextScope(Context? previous) : IDisposable
    {
        public void Dispose() => current = previous;
    }

    private static ContextScope Enter(SemanticModel? model, Func<ISymbol, bool>? hidden)
    {
        var previous = current;
        var context = new Context();
        if (model is not null)
        {
            var root = model.SyntaxTree.GetRoot();
            context.Model = model;
            context.Source = root.ToFullString();
            // Remembered by name so that edits made in several steps, whose
            // text no longer matches the analysis, still find these classes.
            foreach (var type in root.DescendantNodes().OfType<ClassDeclarationSyntax>())
                if (DerivesFromBehavior(model, type))
                    context.Behaviors.Add(type.Identifier.Text);
            current = context;
            (context.Library, context.Diagnostics) = BehaviorBlockLibrary.Discover(model, root, hidden);
        }
        current = context;
        return new ContextScope(previous);
    }

    /// <summary>
    /// A class the editor shows as a behavior. A base named in the class's own
    /// base list is enough; with analysis, a behavior that derives from a
    /// project base class, such as <c>Player : GameBehavior</c>, counts too.
    /// </summary>
    internal static bool IsBehavior(ClassDeclarationSyntax type) =>
        SagaBaseTypes.DerivesFromBehavior(type) ||
        (type.BaseList is not null && current?.Behaviors.Contains(type.Identifier.Text) == true);

    private static bool DerivesFromBehavior(SemanticModel model, ClassDeclarationSyntax type)
    {
        if (SagaBaseTypes.DerivesFromBehavior(type)) return true;
        if (type.BaseList is null || model.GetDeclaredSymbol(type) is not { } symbol) return false;
        for (var baseType = symbol.BaseType; baseType is not null; baseType = baseType.BaseType)
            if (baseType.Name is "SagaBehavior" or "SagaSystem") return true;
        return false;
    }

    /// <summary>The semantic model when <paramref name="node"/> belongs to the text it was made for.</summary>
    private static SemanticModel? ModelFor(SyntaxNode node) =>
        current?.Model is { } model && node.SyntaxTree == model.SyntaxTree ? model : null;

    /// <summary>The documentation id of the method a call resolves to, or null when it cannot be told.</summary>
    private static string? CalledMethod(InvocationExpressionSyntax call)
    {
        if (ModelFor(call) is not { } model) return null;
        var info = model.GetSymbolInfo(call);
        var symbol = info.Symbol ?? (info.CandidateSymbols.Length == 1 ? info.CandidateSymbols[0] : null);
        return (symbol as IMethodSymbol)?.OriginalDefinition.GetDocumentationCommentId();
    }
}
