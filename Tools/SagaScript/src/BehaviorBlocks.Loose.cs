// SPDX-License-Identifier: MPL-2.0
// BehaviorBlocks.Loose.cs
// Blocks with no event above them. They are kept in the behavior's own C#
// file as comment lines at the end of its class, under a line that marks
// them, so the file still builds and the game runs without them:
//
//     // Saga: blocks with no event (not run) 1
//     // Self.Move(0, 1, 0);
//
// The number tells the stacks of one class apart; the editor keeps where
// each stack sits on the canvas, as it does for events. A loose stack takes
// blocks dropped on it and gives them back to an event, but its blocks are
// changed only once they are under an event again, where the language
// service can check them.

using System.Globalization;
using System.Text.Json.Nodes;
using System.Text.RegularExpressions;
using Microsoft.CodeAnalysis;
using Microsoft.CodeAnalysis.CSharp;
using Microsoft.CodeAnalysis.CSharp.Syntax;
using Microsoft.CodeAnalysis.Text;

namespace SagaScript;

internal static partial class BehaviorBlocks
{
    /// <summary>The id segment of a loose stack: "Door/@loose/2", its blocks "Door/@loose/2/0".</summary>
    private const string LooseSegment = "@loose";

    /// <summary>The stack number of a parent id that asks for a new loose stack: "Door/@loose/+".</summary>
    private const string NewLooseStack = "+";

    private const string LooseHeaderText = "// Saga: blocks with no event (not run) ";

    private static readonly Regex LooseHeader =
        new(@"^[ \t]*// Saga: blocks with no event \(not run\) (\d+)[ \t]*$", RegexOptions.CultureInvariant);

    private const string LooseHolder = "__SagaLoose";

    /// <summary>One stack of blocks with no event, read from its comment lines.</summary>
    private sealed record LooseStack(string Type, int Number, int HeaderLine, int LastLine, string Indent,
        IReadOnlyList<string> Content)
    {
        /// <summary>The line (0-based) of the stack's first block.</summary>
        public int FirstLine => HeaderLine + 1;

        public string Id => Type + "/" + LooseSegment + "/" + Number.ToString(CultureInfo.InvariantCulture);
    }

    private static bool IsLooseId(string id)
    {
        var parts = id.Split('/');
        return parts.Length >= 3 && parts[1] == LooseSegment;
    }

    private static bool InsideMember(ClassDeclarationSyntax type, int position) =>
        type.Members.Any(member => member.Span.Contains(position));

    /// <summary>The loose stacks of a class, in the order they are written.</summary>
    private static List<LooseStack> LooseStacks(SourceText text, ClassDeclarationSyntax type)
    {
        var stacks = new List<LooseStack>();
        if (type.OpenBraceToken.IsMissing || type.CloseBraceToken.IsMissing) return stacks;
        var first = text.Lines.GetLineFromPosition(type.OpenBraceToken.Span.End).LineNumber;
        var last = text.Lines.GetLineFromPosition(type.CloseBraceToken.SpanStart).LineNumber;
        for (var line = first; line < last; ++line)
        {
            var header = text.Lines[line];
            var match = LooseHeader.Match(header.ToString());
            if (!match.Success || InsideMember(type, header.Start) ||
                !int.TryParse(match.Groups[1].Value, NumberStyles.None, CultureInfo.InvariantCulture, out var number))
                continue;
            var content = new List<string>();
            var end = line;
            for (var next = line + 1; next < last; ++next)
            {
                var row = text.Lines[next].ToString();
                var trimmed = row.TrimStart(' ', '\t');
                // A blank line, code, a doc comment or the next stack ends this one.
                if (!trimmed.StartsWith("//", StringComparison.Ordinal) ||
                    trimmed.StartsWith("///", StringComparison.Ordinal) || LooseHeader.IsMatch(row) ||
                    InsideMember(type, text.Lines[next].Start))
                    break;
                var rest = trimmed[2..].TrimEnd();
                content.Add(rest.StartsWith(' ') ? rest[1..] : rest);
                end = next;
            }
            var headerText = header.ToString();
            stacks.Add(new LooseStack(type.Identifier.Text, number, line, end,
                headerText[..(headerText.Length - headerText.TrimStart(' ', '\t').Length)], content));
            line = end;
        }
        return stacks;
    }

    /// <summary>
    /// A loose stack's lines read as statements of a method of their own. Line
    /// 2 (0-based) of the holder is the stack's first block line.
    /// </summary>
    private static (SourceText Text, IReadOnlyList<StatementSyntax> Statements) LooseStatements(LooseStack stack)
    {
        var holder = $"class {LooseHolder} {{\nvoid {LooseHolder}() {{\n{string.Join('\n', stack.Content)}\n}}\n}}\n";
        var tree = CSharpSyntaxTree.ParseText(holder, new CSharpParseOptions(LanguageVersion.Latest));
        var method = tree.GetRoot().DescendantNodes().OfType<MethodDeclarationSyntax>().First();
        return (tree.GetText(), method.Body?.Statements ?? default(SyntaxList<StatementSyntax>));
    }

    private const int LooseHolderLines = 2;

    private static JsonArray ProjectLoose(ClassDeclarationSyntax type, SourceText text)
    {
        var stacks = new JsonArray();
        foreach (var stack in LooseStacks(text, type))
        {
            var (holder, statements) = LooseStatements(stack);
            var blocks = ProjectStatements(stack.Id, statements, holder);
            ShiftLines(blocks, stack.FirstLine - LooseHolderLines);
            stacks.Add(new JsonObject
            {
                ["id"] = stack.Id,
                ["number"] = stack.Number,
                ["blocks"] = blocks,
                ["startLine"] = stack.HeaderLine + 1,
                ["endLine"] = stack.LastLine + 1,
            });
        }
        return stacks;
    }

    /// <summary>Moves every start and end line in a projected part by <paramref name="by"/> lines.</summary>
    private static void ShiftLines(JsonNode? node, int by)
    {
        switch (node)
        {
        case JsonArray array:
            foreach (var item in array) ShiftLines(item, by);
            break;
        case JsonObject item:
            foreach (var name in new[] { "startLine", "endLine" })
                if (item[name] is JsonValue line && line.TryGetValue<int>(out var value))
                    item[name] = value + by;
            foreach (var (_, child) in item.ToList())
                if (child is JsonArray or JsonObject) ShiftLines(child, by);
            break;
        }
    }

    // ─── Edits ──────────────────────────────────────────────────────────────

    /// <summary>
    /// An edit that takes a block to a loose stack, out of one, or removes
    /// one; null when the edit has nothing to do with loose blocks.
    /// </summary>
    private static string? ApplyLoose(string source, string kind, JsonObject operation)
    {
        var blockId = operation["blockId"]?.GetValue<string>() ?? "";
        var parentId = operation["parentId"]?.GetValue<string>() ?? "";
        var blockLoose = IsLooseId(blockId);
        var parentLoose = IsLooseId(parentId);
        switch (kind)
        {
        case "insert" when parentLoose:
        {
            var template = Template(Required(operation, "templateId"));
            RequireOwner(template, parentId);
            var code = StatementCode(template, LooseTemplateValues(source, parentId, template, Values(operation)));
            return AddLoose(source, parentId, TargetIndex(operation), code);
        }
        case "paste" when parentLoose:
            return AddLoose(source, parentId, TargetIndex(operation), Required(operation, "value"));
        case "delete" when blockLoose:
            return RemoveLoose(source, blockId);
        case "move" when blockLoose || parentLoose:
            return MoveLoose(source, blockId, parentId, TargetIndex(operation));
        case "setSlot" or "duplicate" or "wrap" or "unwrap" or "rename" or "extract" or "setNote" or "swap"
            when blockLoose:
            throw new BlockEditException("Blocks.NotRun",
                "These blocks have no event, so they are kept as comments and do not run. " +
                "Put them under an event to change them.");
        }
        return null;
    }

    private static string MoveLoose(string source, string blockId, string parentId, int index)
    {
        if (!IsLooseId(blockId))
        {
            // From an event to a loose stack: the block becomes comment lines.
            var removed = Delete(source, blockId, out var code);
            return AddLoose(removed, parentId, index, code);
        }
        var (taken, stack, at) = LooseCode(source, blockId);
        if (!IsLooseId(parentId))
            // Back under an event: the lines become C# again, indented to fit.
            return Paste(RemoveLoose(source, blockId), parentId, index, taken);
        var target = parentId.Split('/');
        if (target.Length != 3)
            throw new BlockEditException("Blocks.NotRun", "Put these blocks under an event to put blocks inside them.");
        var same = target[2] == stack.Number.ToString(CultureInfo.InvariantCulture);
        var (_, statements) = LooseStatements(stack);
        if (same && (at is null || statements.Count == 1)) return source;
        if (same && at is { } from && index > from) --index;
        return AddLoose(RemoveLoose(source, blockId), parentId, index, taken);
    }

    private static (LooseStack Stack, int? Index) FindLoose(string source, string id)
    {
        var parts = id.Split('/');
        if (parts.Length > 4)
            throw new BlockEditException("Blocks.NotRun", "Put these blocks under an event to change what is inside them.");
        var stack = LooseStacks(SourceText.From(source), BehaviorType(Parse(source), parts[0]))
            .FirstOrDefault(item => item.Number.ToString(CultureInfo.InvariantCulture) == parts[2]) ??
            throw new BlockEditException("Blocks.UnknownBlock", $"There is no block '{id}'.");
        if (parts.Length == 3) return (stack, null);
        var (_, statements) = LooseStatements(stack);
        if (!int.TryParse(parts[3], NumberStyles.None, CultureInfo.InvariantCulture, out var index) ||
            index >= statements.Count)
            throw new BlockEditException("Blocks.UnknownBlock", $"There is no block '{id}'.");
        return (stack, index);
    }

    /// <summary>The C# of a loose stack, or of one of its blocks with its note, without indentation.</summary>
    private static (string Code, LooseStack Stack, int? Index) LooseCode(string source, string id)
    {
        var (stack, index) = FindLoose(source, id);
        if (index is not { } at) return (string.Join('\n', stack.Content), stack, null);
        var (holder, statements) = LooseStatements(stack);
        return (BlockText(holder.ToString(), statements[at]), stack, at);
    }

    /// <summary>The source lines (0-based, both ends included) of one block of a stack, its note included.</summary>
    private static (int First, int Last) LooseLines(LooseStack stack, int index)
    {
        var (holder, statements) = LooseStatements(stack);
        var statement = statements[index];
        var first = holder.Lines.GetLineFromPosition(BlockStart(holder.ToString(), statement)).LineNumber;
        var last = holder.Lines.GetLineFromPosition(statement.Span.End).LineNumber;
        return (stack.FirstLine + first - LooseHolderLines, stack.FirstLine + last - LooseHolderLines);
    }

    private static string RemoveLoose(string source, string id)
    {
        var (stack, index) = FindLoose(source, id);
        var text = SourceText.From(source);
        int first;
        int last;
        if (index is { } at && LooseStatements(stack).Statements.Count > 1)
        {
            (first, last) = LooseLines(stack, at);
        }
        else
        {
            // The whole stack goes, with the blank line that set it apart.
            first = stack.HeaderLine;
            last = stack.LastLine;
            if (first > 0 && text.Lines[first - 1].ToString().Trim().Length == 0) --first;
        }
        var start = text.Lines[first].Start;
        return source.Remove(start, text.Lines[last].EndIncludingLineBreak - start);
    }

    /// <summary>
    /// Writes statements as comment lines: into the stack <paramref name="parentId"/>
    /// names, before its block <paramref name="index"/>, or as a new stack at
    /// the end of the class when the stack is "+" or is not there.
    /// </summary>
    private static string AddLoose(string source, string parentId, int index, string code)
    {
        var parts = parentId.Split('/');
        if (parts.Length != 3)
            throw new BlockEditException("Blocks.NotRun", "Put these blocks under an event to put blocks inside them.");
        var lines = code.Replace("\r", "", StringComparison.Ordinal).Split('\n').Select(line => line.TrimEnd()).ToList();
        while (lines.Count > 0 && lines[0].Length == 0) lines.RemoveAt(0);
        while (lines.Count > 0 && lines[^1].Length == 0) lines.RemoveAt(lines.Count - 1);
        if (lines.Count == 0) throw new BlockEditException("Blocks.InvalidCode", "There is nothing to keep.");
        var common = lines.Where(line => line.Length > 0).Min(line => line.Length - line.TrimStart(' ', '\t').Length);
        lines = lines.Select(line => line.Length == 0 ? line : line[common..]).ToList();

        var eol = source.Contains("\r\n", StringComparison.Ordinal) ? "\r\n" : "\n";
        var text = SourceText.From(source);
        var type = BehaviorType(Parse(source), parts[0]);
        var stacks = LooseStacks(text, type);
        string Commented(string indent) =>
            string.Concat(lines.Select(line => indent + (line.Length == 0 ? "//" : "// " + line) + eol));

        var stack = parts[2] == NewLooseStack ? null :
            stacks.FirstOrDefault(item => item.Number.ToString(CultureInfo.InvariantCulture) == parts[2]);
        if (stack is not null)
        {
            var (_, statements) = LooseStatements(stack);
            var line = index >= statements.Count ? stack.LastLine + 1 : LooseLines(stack, Math.Max(0, index)).First;
            return source.Insert(text.Lines[line].Start, Commented(stack.Indent));
        }

        var number = stacks.Count == 0 ? 1 : stacks.Max(item => item.Number) + 1;
        if (parts[2] != NewLooseStack && int.TryParse(parts[2], NumberStyles.None, CultureInfo.InvariantCulture, out var asked))
            number = asked;
        var indent = MemberIndent(source, type);
        var closing = text.Lines.GetLineFromPosition(type.CloseBraceToken.SpanStart);
        var lead = closing.LineNumber > 0 && text.Lines[closing.LineNumber - 1].ToString().Trim().Length > 0 &&
            text.Lines[closing.LineNumber - 1].ToString().Trim() != "{" ? eol : "";
        var written = lead + indent + LooseHeaderText + number.ToString(CultureInfo.InvariantCulture) + eol +
            Commented(indent);
        return source.Insert(closing.Start, written);
    }

    /// <summary>The indentation of the class's members, or four spaces more than its braces.</summary>
    private static string MemberIndent(string source, ClassDeclarationSyntax type)
    {
        var lines = SourceText.From(source).Lines;
        if (type.Members.FirstOrDefault() is { } member)
            return Indentation(source, lines.GetLineFromPosition(member.SpanStart).Start);
        return Indentation(source, lines.GetLineFromPosition(type.CloseBraceToken.SpanStart).Start) + "    ";
    }

    /// <summary>
    /// The values of a palette block dropped on a loose stack. A name or a
    /// variable is picked as it would be in the behavior's first method.
    /// </summary>
    private static string[] LooseTemplateValues(string source, string parentId, BlockTemplate template,
        IReadOnlyList<string?> overrides)
    {
        var root = Parse(source);
        var type = BehaviorType(root, parentId.Split('/')[0]);
        if (type.Members.OfType<MethodDeclarationSyntax>().FirstOrDefault(item => item.Body is not null) is { } method)
            return TemplateValues(root, type.Identifier.Text + "/" + method.Identifier.Text, template, overrides);
        return template.Slots.Select((slot, index) =>
            FormatSlot(slot.Kind, index < overrides.Count && overrides[index] is { } given ? given : slot.Default))
            .ToArray();
    }
}
