// SPDX-License-Identifier: MPL-2.0
// BehaviorBlocks.Edits.cs
// Block edits that reshape code rather than add or remove one block:
// duplicate, put inside an if or a repeat, take out of a container, rename a
// variable, add a function and move a block into a new function. Each one
// still produces one candidate C# text that the language service accepts
// only when it adds no compile error.

using System.Globalization;
using System.Text;
using Microsoft.CodeAnalysis;
using Microsoft.CodeAnalysis.CSharp;
using Microsoft.CodeAnalysis.CSharp.Syntax;
using Microsoft.CodeAnalysis.Text;

namespace SagaScript;

internal static partial class BehaviorBlocks
{
    /// <summary>Whether the behavior <paramref name="type"/> derives from <paramref name="baseName"/>.</summary>
    private static bool DerivesFrom(string type, string baseName)
    {
        if (current?.Model is not { } model) return false;
        var declaration = model.SyntaxTree.GetRoot().DescendantNodes().OfType<ClassDeclarationSyntax>()
            .FirstOrDefault(item => item.Identifier.Text == type);
        for (var symbol = declaration is null ? null : model.GetDeclaredSymbol(declaration)?.BaseType;
             symbol is not null; symbol = symbol.BaseType)
            if (symbol.Name == baseName) return true;
        return false;
    }

    private static (string Parent, int Index) Position(string blockId)
    {
        var cut = blockId.LastIndexOf('/');
        if (cut < 0 || !int.TryParse(blockId[(cut + 1)..], NumberStyles.None, CultureInfo.InvariantCulture, out var index))
            throw new BlockEditException("Blocks.UnknownBlock", $"There is no block '{blockId}'.");
        return (blockId[..cut], index);
    }

    private static void RequireStatementId(string blockId, string what)
    {
        if (FieldId(blockId) is not null)
            throw new BlockEditException("Blocks.Unsupported", $"A variable cannot be {what}.");
    }

    /// <summary>A copy of the block right after it; a let block's copy gets a new name so the C# stays valid.</summary>
    private static string Duplicate(string source, string blockId)
    {
        RequireStatementId(blockId, "duplicated; add a new one instead");
        var root = Parse(source);
        var statement = FindStatement(root, blockId);
        var code = StatementText(source, statement);
        if (statement is LocalDeclarationStatementSyntax { Declaration.Variables: [var variable] })
        {
            var fresh = UniqueLocalName(root, blockId, variable.Identifier.Text);
            var renamed = statement.ReplaceToken(variable.Identifier,
                SyntaxFactory.Identifier(fresh).WithTriviaFrom(variable.Identifier));
            code = StatementText(source, statement, renamed.ToString());
        }
        else if (statement.DescendantNodes().OfType<VariableDeclaratorSyntax>().Any() &&
                 statement is LocalDeclarationStatementSyntax)
        {
            throw new BlockEditException("Blocks.Unsupported", "Declare each variable on its own line first.");
        }
        var (parent, index) = Position(blockId);
        return Insert(source, parent, index + 1, code);
    }

    /// <summary>Puts the block inside a new container, such as an if or a repeat, in the same place.</summary>
    private static string Wrap(string source, string blockId, BlockTemplate template, IReadOnlyList<string?> overrides)
    {
        RequireStatementId(blockId, "put inside another block");
        const string emptyBody = "{{\n}}";
        var at = template.Code.IndexOf(emptyBody, StringComparison.Ordinal);
        if (at < 0)
            throw new BlockEditException("Blocks.NotAContainer", "Pick a block that holds other blocks, such as if or repeat.");
        var (parent, index) = Position(blockId);
        RequireOwner(template, parent);
        var removed = Delete(source, blockId, out var code);
        var values = TemplateValues(Parse(removed), parent, template, overrides);
        // Fill the first body; any other body (an else) stays empty.
        var marked = template.Code[..at] + "{{\n\u0001}}" + template.Code[(at + emptyBody.Length)..];
        var container = StatementCode(template with { Code = marked }, values)
            .Replace("\u0001", Indent(code, "    "), StringComparison.Ordinal);
        return Insert(removed, parent, index, container);
    }

    /// <summary>Takes a container's blocks out of it, in its place, and removes the container.</summary>
    private static string Unwrap(string source, string blockId)
    {
        RequireStatementId(blockId, "taken apart");
        var root = Parse(source);
        var statement = FindStatement(root, blockId);
        var bodies = Describe(statement).Bodies;
        if (bodies.Count == 0)
            throw new BlockEditException("Blocks.NotAContainer", "Only a block that holds other blocks can be taken apart.");
        if (bodies.Skip(1).Any(body => BodyStatements(body.Statement).Count > 0))
            throw new BlockEditException("Blocks.Unsupported", "Empty the else part first, or move its blocks out.");
        var inner = BodyStatements(bodies[0].Statement).Select(item => StatementText(source, item)).ToList();
        var (parent, index) = Position(blockId);
        var result = Delete(source, blockId, out _);
        for (var offset = 0; offset < inner.Count; ++offset)
            result = Insert(result, parent, index + offset, inner[offset]);
        return result;
    }

    /// <summary>
    /// Renames a private field or a let block's local everywhere this file
    /// uses it. Uses the semantic model, so a same-named variable elsewhere
    /// is left alone.
    /// </summary>
    private static string Rename(string source, string blockId, string name)
    {
        name = FormatSlot(BlockSlotKind.Name, name);
        if (SyntaxFacts.GetKeywordKind(name) != SyntaxKind.None || name.StartsWith('@'))
            throw new BlockEditException("Blocks.InvalidValue", $"'{name}' is not a variable name.");
        var root = Parse(source);
        var model = ModelFor(root) ?? throw new BlockEditException("Blocks.NeedsAnalysis",
            "Renaming needs the C# analysis of this exact text; try again once it is up to date.");
        ISymbol? symbol;
        if (FieldId(blockId) is { } field)
        {
            var (_, variable) = FindField(root, field.Type, field.Name);
            symbol = model.GetDeclaredSymbol(variable);
            if (symbol is null || symbol.DeclaredAccessibility != Accessibility.Private ||
                symbol.ContainingType.DeclaringSyntaxReferences.Length > 1)
                throw new BlockEditException("Blocks.Unsupported",
                    "Only a private variable of a behavior in one file can be renamed from Blocks; rename it in C# so other files follow.");
        }
        else if (FindStatement(root, blockId) is LocalDeclarationStatementSyntax { Declaration.Variables: [var local] })
        {
            symbol = model.GetDeclaredSymbol(local);
        }
        else
        {
            throw new BlockEditException("Blocks.Unsupported", "Pick a variable or a let block to rename.");
        }
        if (symbol is null) throw new BlockEditException("Blocks.NeedsAnalysis", "The variable could not be found in the C# analysis.");
        if (symbol.Name == name) return source;

        var uses = root.DescendantTokens().Where(token => token.IsKind(SyntaxKind.IdentifierToken) && token.Text == symbol.Name &&
            token.Parent switch
            {
                VariableDeclaratorSyntax declarator => SymbolEqualityComparer.Default.Equals(model.GetDeclaredSymbol(declarator), symbol),
                IdentifierNameSyntax identifier => SymbolEqualityComparer.Default.Equals(model.GetSymbolInfo(identifier).Symbol, symbol),
                _ => false,
            }).ToList();
        foreach (var use in uses)
        {
            if (model.LookupSymbols(use.SpanStart, name: name).Any(item => item.Kind is not SymbolKind.Method and not SymbolKind.NamedType ||
                    item.ContainingType is not null && SymbolEqualityComparer.Default.Equals(item.ContainingType, symbol.ContainingType)))
                throw new BlockEditException("Blocks.NameTaken", $"'{name}' is already used here.");
        }
        var builder = new StringBuilder(source);
        foreach (var use in uses.OrderByDescending(item => item.SpanStart))
            builder.Remove(use.SpanStart, use.Span.Length).Insert(use.SpanStart, name);
        return builder.ToString();
    }

    private static string AddFunction(string source, string typeName, string name)
    {
        var root = Parse(source);
        var type = BehaviorType(root, typeName);
        name = FunctionName(type, typeName, name);
        return InsertMember(source, type, $"private void {name}()\n{{\n}}", atStart: false);
    }

    /// <summary>A new function name for <paramref name="type"/>, checked against the names it already has.</summary>
    private static string FunctionName(ClassDeclarationSyntax type, string typeName, string name)
    {
        name = FormatSlot(BlockSlotKind.Name, name);
        if (SyntaxFacts.GetKeywordKind(name) != SyntaxKind.None || name.StartsWith('@'))
            throw new BlockEditException("Blocks.InvalidValue", $"'{name}' is not a function name.");
        if (type.Members.OfType<MethodDeclarationSyntax>().Any(item => item.Identifier.Text == name) ||
            Fields(type).Any(item => item.Variable.Identifier.Text == name) ||
            type.Members.OfType<PropertyDeclarationSyntax>().Any(item => item.Identifier.Text == name) ||
            EventMethods.Any(item => item.Method == name) || name == typeName)
            throw new BlockEditException("Blocks.NameTaken", $"{typeName} already has '{name}'.");
        return name;
    }

    /// <summary>
    /// Moves a block into a new function of its behavior and leaves a call in
    /// its place. Values the block reads from its event, such as a let block's
    /// variable or deltaTime, become the function's parameters.
    /// </summary>
    private static string Extract(string source, string blockId, string name)
    {
        RequireStatementId(blockId, "moved into a function");
        var root = Parse(source);
        var model = ModelFor(root) ?? throw new BlockEditException("Blocks.NeedsAnalysis",
            "Moving a block into a function needs the C# analysis of this exact text; try again once it is up to date.");
        var typeName = blockId.Split('/')[0];
        var type = BehaviorType(root, typeName);
        name = FunctionName(type, typeName, name);
        var statement = FindStatement(root, blockId);
        var control = model.AnalyzeControlFlow(statement);
        var flow = model.AnalyzeDataFlow(statement);
        if (control is not { Succeeded: true } || flow is not { Succeeded: true })
            throw new BlockEditException("Blocks.NeedsAnalysis", "The block could not be read in the C# analysis.");
        if (control.ExitPoints.Length > 0)
            throw new BlockEditException("Blocks.Unsupported",
                "This block has a stop, break or continue that leaves it; it cannot move into a function.");
        static bool IsVariable(ISymbol symbol) => symbol is ILocalSymbol or IParameterSymbol { IsThis: false };
        var changed = flow.WrittenInside.FirstOrDefault(symbol => IsVariable(symbol) &&
            !flow.VariablesDeclared.Contains(symbol, SymbolEqualityComparer.Default));
        if (changed is not null)
            throw new BlockEditException("Blocks.Unsupported",
                $"This block changes '{changed.Name}', which belongs to the event; make it a variable of the behavior first.");
        var usedAfter = flow.VariablesDeclared.FirstOrDefault(symbol => flow.ReadOutside.Contains(symbol, SymbolEqualityComparer.Default));
        if (usedAfter is not null)
            throw new BlockEditException("Blocks.Unsupported", $"'{usedAfter.Name}' is used after this block, so it has to stay here.");

        var inputs = flow.DataFlowsIn.Where(IsVariable)
            .OrderBy(symbol => symbol.Locations.FirstOrDefault()?.SourceSpan.Start ?? 0).ToList();
        string TypeOf(ISymbol symbol) => (symbol switch
        {
            ILocalSymbol local => local.Type,
            IParameterSymbol parameter => parameter.Type,
            _ => null,
        })?.ToMinimalDisplayString(model, statement.SpanStart) ?? "object";
        var parameters = string.Join(", ", inputs.Select(symbol => TypeOf(symbol) + " " + symbol.Name));
        var arguments = string.Join(", ", inputs.Select(symbol => symbol.Name));
        var body = Indent(StatementText(source, statement), "    ");
        var function = $"private void {name}({parameters})\n{{\n{body}}}";

        var (parent, index) = Position(blockId);
        var removed = Delete(source, blockId, out _);
        var called = Insert(removed, parent, index, $"{name}({arguments});");
        return InsertMember(called, BehaviorType(Parse(called), typeName), function, atStart: false);
    }
}
