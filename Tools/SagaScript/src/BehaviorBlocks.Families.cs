// SPDX-License-Identifier: MPL-2.0
// BehaviorBlocks.Families.cs
// One block for one job. Blocks that do the same job in slightly different
// ways, such as "when Jump is pressed" and "when Jump is held", are one block
// whose word is picked from a list. Each choice still writes its own C#, and
// that C# reads back as the block with the same word chosen, so nothing about
// the script changes: only the palette shows one block instead of several.

using Microsoft.CodeAnalysis.CSharp;
using Microsoft.CodeAnalysis.CSharp.Syntax;
using Microsoft.CodeAnalysis.Text;

namespace SagaScript;

internal static partial class BehaviorBlocks
{
    /// <summary>Where a label shows its chosen word.</summary>
    private const string ChoiceMark = "{~}";

    /// <summary>
    /// The blocks that are one block, each with the word it is picked by.
    /// The first one stands for the family in the palette.
    /// </summary>
    private static readonly (string Id, string Choice)[][] Families =
    [
        [("control.if-pressed", "pressed"), ("control.if-held", "held"), ("control.if-released", "released")],
        [("motion.move", "once"), ("motion.glide", "each second")],
        [("motion.rotate", "once"), ("motion.spin", "each second")],
        [("motion.set-y", "height"), ("motion.set-x", "side"), ("motion.set-z", "depth")],
        [("motion.position", "the point"), ("motion.go-to-object", "the object")],
        [("motion.step", "forward"), ("motion.step-back", "back"), ("motion.rise", "up"), ("motion.lower", "down"),
         ("motion.shift", "right"), ("motion.shift-left", "left")],
        // What a block changes: this object, or another one by its scene id.
        [("game.active", "me"), ("game.object-active", "the object")],
        [("looks.visible", "me"), ("game.object-shown", "the object")],
        [("looks.color", "me"), ("game.object-color", "the object")],
        [("detect.my-y", "height"), ("detect.my-x", "side"), ("detect.my-z", "depth")],
        [("math.round", "off"), ("math.floor", "down"), ("math.ceiling", "up")],
        [("math.sine", "sine"), ("math.cosine", "cosine")],
        [("math.smaller", "smaller"), ("math.larger", "larger")],
        [("control.if-more", "is more than"), ("control.if-less", "is less than"), ("control.if-equals", "equals")],
        [("control.if-and", "and"), ("control.if-or", "or")],
        [("variable.change", "change"), ("variable.reduce", "reduce")],
        [("replay.pause", "pause"), ("replay.resume", "resume")],
        [("game.destroy", "this object"), ("game.destroy-touched", "the touched object"),
         ("game.object-remove", "the object")],
        [("game.copy", "in its place"), ("game.copy-at", "at")],
        [("control.if", "then"), ("control.if-else", "then, otherwise")],
        [("looks.size-percent", "evenly"), ("motion.scale", "by axis")],
        [("looks.grow", "grow"), ("looks.multiply-size", "multiply")],
        [("motion.face-direction", "face"), ("motion.rotation", "set rotation to")],
    ];

    private static readonly Dictionary<string, (string Family, string Choice)> FamilyIndex =
        Families.SelectMany(family => family.Select(member => (member.Id, Family: family[0].Id, member.Choice)))
            .ToDictionary(member => member.Id, member => (member.Family, member.Choice), StringComparer.Ordinal);

    /// <summary>
    /// The family a block belongs to, named by the block the palette shows,
    /// and its word there; null for a block of its own. A library's families
    /// come from [SagaBlock] Family and Choice.
    /// </summary>
    private static (string Family, string Choice)? FamilyOf(string templateId)
    {
        if (FamilyIndex.TryGetValue(templateId, out var member)) return member;
        if (!templateId.StartsWith(BehaviorBlockLibrary.ApiPrefix, StringComparison.Ordinal)) return null;
        var template = AllTemplates.FirstOrDefault(item => item.Id == templateId);
        if (template is not { Family.Length: > 0 }) return null;
        var head = AllTemplates.First(item => item.Family == template.Family);
        return (head.Id, template.Choice);
    }

    /// <summary>The words a block can be switched to, in the family's order; empty for a block of its own.</summary>
    private static IReadOnlyList<(string Id, string Choice)> Choices(string templateId)
    {
        if (FamilyOf(templateId) is not { } member) return [];
        if (FamilyIndex.ContainsKey(templateId)) return Families.First(family => family[0].Id == member.Family);
        var family = AllTemplates.First(item => item.Id == templateId).Family;
        return AllTemplates.Where(item => item.Family == family).Select(item => (item.Id, item.Choice)).ToList();
    }

    /// <summary>The word a label shows where it has <see cref="ChoiceMark"/>.</summary>
    private static Token ChoiceToken(BlockTemplate template) =>
        new("choice", template.Choice.Length > 0 ? template.Choice : FamilyOf(template.Id)?.Choice ?? "");

    /// <summary>
    /// Changes a block to another one of its family, such as "pressed" to
    /// "held". Its values go to the boxes of the same name, or in order when
    /// the two blocks have as many boxes; a container keeps its blocks.
    /// </summary>
    private static string Swap(string source, string blockId, BlockTemplate template)
    {
        RequireStatementId(blockId, "switched to another block");
        var root = Parse(source);
        var statement = FindStatement(root, blockId);
        var description = Describe(statement);
        if (description.TemplateId == template.Id) return source;
        if (FamilyOf(description.TemplateId) is not { } family || FamilyOf(template.Id)?.Family != family.Family)
            throw new BlockEditException("Blocks.NotAChoice", "This block cannot be switched to that one.");
        var (parent, _) = Position(blockId);
        RequireOwner(template, parent);

        // An otherwise part is added empty, and taken away only when it is empty.
        if (statement is IfStatementSyntax plain && template.Id is "control.if" or "control.if-else" &&
            description.TemplateId is "control.if" or "control.if-else")
            return template.Id == "control.if-else" ? AddOtherwise(source, plain) : RemoveOtherwise(source, plain);

        // Adding and taking away are the same statement with another operator.
        if (statement is ExpressionStatementSyntax { Expression: AssignmentExpressionSyntax assignment } &&
            template.Id is "variable.change" or "variable.reduce")
        {
            var written = template.Id == "variable.change" ? "+=" : "-=";
            return source.Remove(assignment.OperatorToken.SpanStart, assignment.OperatorToken.Span.Length)
                .Insert(assignment.OperatorToken.SpanStart, written);
        }

        var values = TemplateValues(root, parent, template, []);
        for (var slot = 0; slot < template.Slots.Length; ++slot)
        {
            var wanted = template.Slots[slot];
            var old = description.Slots.FirstOrDefault(item => item.Name == wanted.Name) ??
                (description.Slots.Count == template.Slots.Length ? description.Slots[slot] : null);
            if (old is not null && SwapValue(old, wanted.Kind) is { } value) values[slot] = value;
        }
        var code = StatementCode(template, values);
        var replacement = SyntaxFactory.ParseStatement(code);

        // An if keeps its blocks and its else: only the test changes.
        if (statement is IfStatementSyntax branch)
        {
            if (replacement is not IfStatementSyntax { Condition: var condition })
                throw new BlockEditException("Blocks.NotAChoice", "This block cannot be switched to that one.");
            return source.Remove(branch.Condition.SpanStart, branch.Condition.Span.Length)
                .Insert(branch.Condition.SpanStart, condition.ToString());
        }
        if (description.Bodies.Count > 0 || replacement is IfStatementSyntax)
            throw new BlockEditException("Blocks.NotAChoice", "This block cannot be switched to that one.");
        return source.Remove(statement.SpanStart, statement.Span.Length).Insert(statement.SpanStart, code);
    }

    private static string AddOtherwise(string source, IfStatementSyntax branch)
    {
        if (branch.Else is not null) return source;
        var text = SourceText.From(source);
        var indent = Indentation(source, text.Lines.GetLineFromPosition(branch.SpanStart).Start);
        return source.Insert(branch.Statement.Span.End, "\n" + indent + "else\n" + indent + "{\n" + indent + "}");
    }

    private static string RemoveOtherwise(string source, IfStatementSyntax branch)
    {
        if (branch.Else is not { } otherwise) return source;
        if (BodyStatements(otherwise.Statement).Count > 0)
            throw new BlockEditException("Blocks.Unsupported", "Empty the otherwise part first, or move its blocks out.");
        var start = branch.Statement.Span.End;
        return source.Remove(start, otherwise.Span.End - start);
    }

    /// <summary>
    /// A value as C# for a box of <paramref name="kind"/>. C# that is not a
    /// plain value stays as it is; a plain value of another kind, such as
    /// true for a number box, gives way to the new box's own value (null).
    /// </summary>
    private static string? SwapValue(Slot old, BlockSlotKind kind)
    {
        if (!old.Editable) return old.Node.ToString();
        var numeric = old.Kind is BlockSlotKind.Number or BlockSlotKind.Rate;
        if (old.Kind == kind || numeric && kind is BlockSlotKind.Number or BlockSlotKind.Rate)
            return FormatSlot(kind, old.Value);
        if (numeric && kind == BlockSlotKind.Expression) return FormatSlot(BlockSlotKind.Number, old.Value);
        return old.Kind == BlockSlotKind.Expression ? old.Node.ToString() : null;
    }
}
