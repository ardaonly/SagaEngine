// SPDX-License-Identifier: MPL-2.0
// BehaviorBlocks.Notes.cs
// What a block carries besides its statement: the // comment lines right
// above it (its note, which moves, copies and goes away with the block), the
// variables it can read (offered when a value is typed) and its C# as it is
// copied, so a block pasted elsewhere is the same C# again.

using System.Text.Json.Nodes;
using Microsoft.CodeAnalysis;
using Microsoft.CodeAnalysis.CSharp;
using Microsoft.CodeAnalysis.CSharp.Syntax;
using Microsoft.CodeAnalysis.Text;

namespace SagaScript;

internal static partial class BehaviorBlocks
{
    // ─── Notes ──────────────────────────────────────────────────────────────

    /// <summary>
    /// The // comments on their own lines right above a statement, with no
    /// blank line between them and it. A comment after code on the same line
    /// or above a blank line is not part of the block.
    /// </summary>
    private static List<SyntaxTrivia> NoteComments(StatementSyntax statement)
    {
        var trivia = statement.GetLeadingTrivia();
        var notes = new List<SyntaxTrivia>();
        var at = trivia.Count - 1;
        if (at >= 0 && trivia[at].IsKind(SyntaxKind.WhitespaceTrivia)) --at;
        while (at >= 1 && trivia[at].IsKind(SyntaxKind.EndOfLineTrivia) &&
               trivia[at - 1].IsKind(SyntaxKind.SingleLineCommentTrivia))
        {
            var comment = at - 1;
            var before = comment - 1;
            if (before >= 0 && trivia[before].IsKind(SyntaxKind.WhitespaceTrivia)) --before;
            if (before >= 0 && !trivia[before].IsKind(SyntaxKind.EndOfLineTrivia)) break;
            notes.Insert(0, trivia[comment]);
            at = before;
        }
        return notes;
    }

    private static string NoteLine(SyntaxTrivia comment)
    {
        var text = comment.ToString()[2..];
        return text.StartsWith(' ') ? text[1..] : text;
    }

    /// <summary>A block's note, one line per comment line; empty when it has none.</summary>
    private static string Note(StatementSyntax statement) =>
        string.Join('\n', NoteComments(statement).Select(NoteLine).Select(line => line.TrimEnd()));

    /// <summary>The start of the line of a statement's first note line, or of the statement itself.</summary>
    private static int BlockStart(string source, StatementSyntax statement)
    {
        var notes = NoteComments(statement);
        var lines = SourceText.From(source).Lines;
        return notes.Count > 0 ? lines.GetLineFromPosition(notes[0].SpanStart).Start :
            lines.GetLineFromPosition(statement.SpanStart).Start;
    }

    /// <summary>A block as it is copied: its note lines and its C#, with the indentation of its first line taken off.</summary>
    private static string BlockText(string source, StatementSyntax statement, string? text = null)
    {
        var note = NoteComments(statement).Select(comment => "//" + comment.ToString()[2..].TrimEnd() + "\n");
        return string.Concat(note) + StatementText(source, statement, text);
    }

    /// <summary>The same as <see cref="BlockText"/>, read from the projected text without copying it.</summary>
    private static string CopyText(SourceText text, StatementSyntax statement)
    {
        var line = text.Lines.GetLineFromPosition(statement.SpanStart).ToString();
        var indent = line[..(line.Length - line.TrimStart(' ', '\t').Length)];
        var body = string.Join('\n', statement.ToString().Split('\n').Select(item => item.TrimEnd('\r'))
            .Select((item, index) => index == 0 ? item :
                item.StartsWith(indent, StringComparison.Ordinal) ? item[indent.Length..] : item.TrimStart()));
        var note = NoteComments(statement).Select(comment => "//" + comment.ToString()[2..].TrimEnd() + "\n");
        return string.Concat(note) + body;
    }

    /// <summary>Removes a statement's lines together with its note.</summary>
    private static string RemoveBlockLines(string source, StatementSyntax statement, out bool withNote)
    {
        var text = SourceText.From(source);
        var first = text.Lines.GetLineFromPosition(statement.SpanStart);
        var last = text.Lines.GetLineFromPosition(statement.Span.End);
        var ownsLines = source[first.Start..statement.SpanStart].All(char.IsWhiteSpace) &&
            source[statement.Span.End..last.End].All(char.IsWhiteSpace);
        withNote = ownsLines && NoteComments(statement).Count > 0;
        if (!withNote) return RemoveLines(source, statement);
        var start = BlockStart(source, statement);
        return source.Remove(start, last.EndIncludingLineBreak - start);
    }

    /// <summary>
    /// Writes a block's note as // lines right above it, in place of the note
    /// it had; an empty note removes it.
    /// </summary>
    private static string SetNote(string source, string blockId, string note)
    {
        RequireStatementId(blockId, "given a note here; write it in C#");
        var root = Parse(source);
        var statement = FindStatement(root, blockId);
        var line = SourceText.From(source).Lines.GetLineFromPosition(statement.SpanStart);
        if (!source[line.Start..statement.SpanStart].All(char.IsWhiteSpace))
            throw new BlockEditException("Blocks.Unsupported", "Put this block on its own line first.");
        var lines = note.Replace("\r", "", StringComparison.Ordinal).Split('\n').Select(item => item.TrimEnd()).ToList();
        while (lines.Count > 0 && lines[0].Length == 0) lines.RemoveAt(0);
        while (lines.Count > 0 && lines[^1].Length == 0) lines.RemoveAt(lines.Count - 1);
        var indent = Indentation(source, line.Start);
        var written = string.Concat(lines.Select(item => indent + (item.Length == 0 ? "//" : "// " + item) + "\n"));
        var start = BlockStart(source, statement);
        return source.Remove(start, line.Start - start).Insert(start, written);
    }

    // ─── Paste ──────────────────────────────────────────────────────────────

    /// <summary>
    /// Puts C# statements, such as a copied block, into a body. The text must
    /// be whole statements; it is indented to fit where it goes.
    /// </summary>
    private static string Paste(string source, string parentId, int index, string code)
    {
        var lines = code.Replace("\r", "", StringComparison.Ordinal).Split('\n').Select(line => line.TrimEnd()).ToList();
        while (lines.Count > 0 && lines[0].Length == 0) lines.RemoveAt(0);
        while (lines.Count > 0 && lines[^1].Length == 0) lines.RemoveAt(lines.Count - 1);
        if (lines.Count == 0) throw new BlockEditException("Blocks.InvalidCode", "There is nothing to paste.");
        var common = lines.Where(line => line.Length > 0)
            .Min(line => line.Length - line.TrimStart(' ', '\t').Length);
        var text = string.Join('\n', lines.Select(line => line.Length == 0 ? line : line[common..]));

        const string Method = "__SagaPaste";
        var wrapped = CSharpSyntaxTree.ParseText($"class {Method} {{ void {Method}() {{\n{text}\n}} }}",
            new CSharpParseOptions(LanguageVersion.Latest)).GetRoot();
        var holder = wrapped.ChildNodes().OfType<ClassDeclarationSyntax>().ToList();
        if (wrapped.GetDiagnostics().Any(item => item.Severity == DiagnosticSeverity.Error) || holder.Count != 1 ||
            holder[0].Members is not [MethodDeclarationSyntax { Body.Statements.Count: > 0 } method] ||
            method.Identifier.Text != Method || wrapped.ChildNodes().Count() != 1)
            throw new BlockEditException("Blocks.InvalidCode", "Only whole C# statements can be pasted as blocks.");
        RequireOwnerFunctions(parentId, method);
        return Insert(source, parentId, index, text);
    }

    /// <summary>A pasted call of another behavior's function would not compile; say so in words.</summary>
    private static void RequireOwnerFunctions(string parentId, MethodDeclarationSyntax pasted)
    {
        var owner = parentId.Split('/')[0];
        foreach (var call in pasted.DescendantNodes().OfType<InvocationExpressionSyntax>())
        {
            var functions = AllTemplates.Where(item => item.OwnerType.Length > 0 && item.Target == Flat(call.Expression)).ToList();
            if (functions.Count > 0 && !functions.Any(item => item.OwnerType == owner || DerivesFrom(owner, item.OwnerType)))
                RequireOwner(functions[0], parentId);
        }
    }

    // ─── Scope ──────────────────────────────────────────────────────────────

    /// <summary>
    /// The variables code at <paramref name="child"/> can read, nearest first:
    /// locals declared before it, loop variables, the method's parameters and
    /// the behavior's fields. With <paramref name="child"/> null every
    /// statement of <paramref name="start"/> counts, as for the end of a body.
    /// </summary>
    private static JsonArray Scope(SyntaxNode? child, SyntaxNode start)
    {
        var scope = new JsonArray();
        var seen = new HashSet<string>(StringComparer.Ordinal);
        void Add(SyntaxToken name, string type, string kind)
        {
            if (name.Text.Length == 0 || !seen.Add(name.Text)) return;
            scope.Add(new JsonObject { ["name"] = name.Text, ["type"] = type, ["kind"] = kind });
        }
        for (SyntaxNode? node = start; node is not null; child = node, node = node.Parent)
        {
            switch (node)
            {
            case BlockSyntax block:
                foreach (var statement in block.Statements.Reverse())
                {
                    if (child is not null && statement.SpanStart >= child.SpanStart) continue;
                    if (statement is LocalDeclarationStatementSyntax local)
                        foreach (var variable in local.Declaration.Variables.Reverse())
                            Add(variable.Identifier, LocalType(local.Declaration.Type, variable), "local");
                }
                break;
            case ForStatementSyntax { Declaration: { } declaration } loop when child == loop.Statement:
                foreach (var variable in declaration.Variables)
                    Add(variable.Identifier, LocalType(declaration.Type, variable), "local");
                break;
            case ForEachStatementSyntax loop when child == loop.Statement:
                Add(loop.Identifier, LocalType(loop.Type, loop), "local");
                break;
            case MethodDeclarationSyntax method:
                foreach (var parameter in method.ParameterList.Parameters)
                    Add(parameter.Identifier, parameter.Type?.ToString() ?? "", "parameter");
                break;
            case ClassDeclarationSyntax type:
                foreach (var (field, variable) in Fields(type))
                    Add(variable.Identifier, field.Declaration.Type.ToString(), "field");
                return scope;
            }
        }
        return scope;
    }

    /// <summary>A local's type as written, or what "var" stands for when the C# analysis knows it.</summary>
    private static string LocalType(TypeSyntax type, SyntaxNode declaration)
    {
        if (!type.IsVar || ModelFor(declaration) is not { } model) return type.ToString();
        return model.GetDeclaredSymbol(declaration) is ILocalSymbol local && local.Type.TypeKind != TypeKind.Error
            ? local.Type.ToMinimalDisplayString(model, declaration.SpanStart)
            : type.ToString();
    }
}
