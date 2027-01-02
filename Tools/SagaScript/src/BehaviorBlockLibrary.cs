// SPDX-License-Identifier: MPL-2.0
// BehaviorBlockLibrary.cs
// Blocks that come from C# itself, found without any markup. A public void
// method a behavior can call, on a member such as Self or Log, on a base
// class or on a public static class, in the engine API, in a package
// assembly or in the project, becomes a palette block: its words come from
// its name ("LookAt" reads "look at"), its value boxes from its parameters,
// and the C# it writes is a plain call of that method. A behavior's own
// functions become blocks too, so a function written once in C# can be used
// from Blocks right away.
//
// [SagaBlock] is optional. It changes the words, category, level or
// description, gives the exact statement with Code, offers a method that
// would not be found on its own (one that returns a value, say), or hides a
// method with Hidden = true. A [SagaBlock] method that returns bool, has no
// Code and a label that starts with "if" is a question, so its block is an
// "if" with a body: "if on the ground".
//
// Nothing here runs project code: methods are read through Roslyn symbols.

using System.Globalization;
using System.Text;
using System.Text.Json.Nodes;
using Microsoft.CodeAnalysis;
using Microsoft.CodeAnalysis.CSharp;
using Microsoft.CodeAnalysis.CSharp.Syntax;

namespace SagaScript;

internal static class BehaviorBlockLibrary
{
    public const string AttributeName = "SagaBlockAttribute";
    public const string ApiPrefix = "api:";
    public const string FunctionPrefix = "function:";

    private static readonly string[] KnownCategories =
    [
        BehaviorBlocks.Events, BehaviorBlocks.Control, BehaviorBlocks.Motion, BehaviorBlocks.Looks,
        BehaviorBlocks.Game, BehaviorBlocks.Variables, BehaviorBlocks.Physics, BehaviorBlocks.Code,
        BehaviorBlocks.Detect,
    ];

    /// <summary>
    /// The blocks the methods visible to <paramref name="model"/> declare, and
    /// a diagnostic for each [SagaBlock] that cannot become one.
    /// <paramref name="hidden"/> names symbols whose package is not enabled.
    /// </summary>
    public static (IReadOnlyList<BlockTemplate> Templates, JsonArray Diagnostics) Discover(
        SemanticModel model, SyntaxNode root, Func<ISymbol, bool>? hidden)
    {
        var templates = new List<BlockTemplate>();
        var diagnostics = new JsonArray();
        var compilation = model.Compilation;
        // Every behavior in the file and the classes it derives from: a block
        // written on a base class's member reads the same in each of them.
        var behaviors = root.DescendantNodes().OfType<ClassDeclarationSyntax>()
            .Where(BehaviorBlocks.IsBehavior)
            .Select(declaration => model.GetDeclaredSymbol(declaration))
            .OfType<INamedTypeSymbol>().ToList();
        var scope = behaviors.Count == 0
            ? BaseChain(FindScriptBase(compilation))
            : behaviors.SelectMany(BaseChain).Distinct<INamedTypeSymbol>(SymbolEqualityComparer.Default).ToList();
        var taken = new HashSet<string>(StringComparer.Ordinal);
        var context = new Scope(model, scope, behaviors, behaviors.Count == 0 ? 0 :
            behaviors[0].DeclaringSyntaxReferences.FirstOrDefault()?.Span.Start ?? 0);
        var builtIn = BehaviorBlocks.BuiltInCallees;

        void Add(BlockTemplate? template)
        {
            if (template is null || !taken.Add(template.Id)) return;
            // The built-in blocks already show these calls with words of their own.
            if (builtIn.Contains(template.Target)) return;
            templates.Add(template);
        }

        // Methods marked [SagaBlock], wherever they are.
        foreach (var assembly in LibraryAssemblies(compilation))
        {
            foreach (var method in Methods(assembly.GlobalNamespace))
            {
                var attribute = method.GetAttributes().FirstOrDefault(IsBlockAttribute);
                if (attribute is null || Named(attribute, "Hidden") is "True") continue;
                if (IsHidden(method, hidden)) continue;
                if (method.DeclaredAccessibility is not (Accessibility.Public or Accessibility.Internal) &&
                    !InScope(method.ContainingType, scope))
                    continue;
                Add(FromMethod(method, Options.From(attribute, method), context, diagnostics));
            }
        }

        // Methods found without markup.
        foreach (var method in Discoverable(compilation, scope, behaviors, root, model))
        {
            if (method.GetAttributes().Any(IsBlockAttribute) || IsHidden(method, hidden)) continue;
            Add(FromMethod(method, Options.Automatic(method), context, null));
        }

        // A behavior's own functions, in the order they are written.
        foreach (var type in root.DescendantNodes().OfType<ClassDeclarationSyntax>().Where(BehaviorBlocks.IsBehavior))
        {
            foreach (var declaration in type.Members.OfType<MethodDeclarationSyntax>())
            {
                if (model.GetDeclaredSymbol(declaration) is not { } method) continue;
                if (method.GetAttributes().Any(IsBlockAttribute)) continue;
                if (FromFunction(type, declaration, method) is { } template && taken.Add(template.Id))
                    templates.Add(template);
            }
        }
        return (templates, diagnostics);
    }

    private static bool IsBlockAttribute(AttributeData attribute) =>
        attribute.AttributeClass?.Name is AttributeName or "SagaBlock";

    private static string Named(AttributeData attribute, string name) =>
        attribute.NamedArguments.FirstOrDefault(item => item.Key == name).Value.Value?.ToString() ?? "";

    private static bool IsHidden(IMethodSymbol method, Func<ISymbol, bool>? hidden) =>
        hidden?.Invoke(method) == true || hidden?.Invoke(method.ContainingType) == true;

    /// <summary>What a block's words and C# come from: the attribute, or the method itself.</summary>
    private sealed record Options(string Label, string Category, string Level, string Code, string Description,
        bool Reported, string Faster = "", string Family = "", string Choice = "")
    {
        public static Options From(AttributeData attribute, IMethodSymbol method)
        {
            var label = attribute.ConstructorArguments.FirstOrDefault().Value as string ?? "";
            var description = Named(attribute, "Description");
            return new Options(string.IsNullOrWhiteSpace(label) ? AutomaticLabel(method) : label,
                Named(attribute, "Category"),
                attribute.NamedArguments.FirstOrDefault(item => item.Key == "Level").Value.Value is 1 ? "Low" : "High",
                Named(attribute, "Code"), description.Length > 0 ? description : Summary(method), true,
                Named(attribute, "Faster"), Named(attribute, "Family"), Named(attribute, "Choice"));
        }

        public static Options Automatic(IMethodSymbol method) =>
            new(AutomaticLabel(method), "", "High", "", Summary(method), false);
    }

    /// <summary>Where blocks are read from: the analysis and the behaviors of the file.</summary>
    private sealed record Scope(SemanticModel Model, IReadOnlyList<INamedTypeSymbol> Chain,
        IReadOnlyList<INamedTypeSymbol> Behaviors, int Position);

    // ─── Finding methods without markup ────────────────────────────────────

    /// <summary>
    /// Public void methods a behavior can call: on its base classes, on the
    /// types of its members (Self, Log, a project's Audio), and on public
    /// static classes of the project and its packages.
    /// </summary>
    private static IEnumerable<IMethodSymbol> Discoverable(Compilation compilation,
        IReadOnlyList<INamedTypeSymbol> scope, IReadOnlyList<INamedTypeSymbol> behaviors, SyntaxNode root,
        SemanticModel model)
    {
        var libraries = LibraryAssemblies(compilation).ToList();
        bool FromLibrary(ISymbol symbol) => libraries.Contains(symbol.ContainingAssembly, SymbolEqualityComparer.Default);
        var declaredHere = root.DescendantNodes().OfType<ClassDeclarationSyntax>()
            .Where(BehaviorBlocks.IsBehavior)
            .Select(declaration => model.GetDeclaredSymbol(declaration))
            .OfType<INamedTypeSymbol>().ToList();

        // A base class the file does not declare: its own functions are blocks
        // in every behavior that derives from it.
        foreach (var type in scope)
        {
            if (!FromLibrary(type) || declaredHere.Contains(type, SymbolEqualityComparer.Default)) continue;
            foreach (var method in type.GetMembers().OfType<IMethodSymbol>())
                if (method.DeclaredAccessibility is Accessibility.Public or Accessibility.Protected or
                        Accessibility.ProtectedOrInternal && !method.IsStatic && Eligible(method))
                    yield return method;
        }

        // The members a behavior reaches its world through.
        var reached = new HashSet<INamedTypeSymbol>(SymbolEqualityComparer.Default);
        foreach (var type in scope)
        {
            foreach (var property in type.GetMembers().OfType<IPropertySymbol>())
            {
                if (property.IsStatic || property.GetMethod is null || property.IsIndexer) continue;
                if (property.DeclaredAccessibility == Accessibility.Private &&
                    !behaviors.Contains(type, SymbolEqualityComparer.Default))
                    continue;
                if (property.Type is not INamedTypeSymbol reachedType || !FromLibrary(reachedType) ||
                    InScope(reachedType, scope) || !reached.Add(reachedType))
                    continue;
                for (var current = reachedType; current is not null && FromLibrary(current); current = current.BaseType)
                    foreach (var method in current.GetMembers().OfType<IMethodSymbol>())
                        if (method.DeclaredAccessibility == Accessibility.Public && !method.IsStatic && Eligible(method))
                            yield return method;
            }
        }

        // Public static classes: Score.Add(10).
        foreach (var assembly in libraries)
        {
            foreach (var type in Types(assembly.GlobalNamespace))
            {
                if (!type.IsStatic || type.DeclaredAccessibility != Accessibility.Public) continue;
                if (type.ContainingType is { DeclaredAccessibility: not Accessibility.Public }) continue;
                foreach (var method in type.GetMembers().OfType<IMethodSymbol>())
                    if (method.DeclaredAccessibility == Accessibility.Public && method.IsStatic && Eligible(method))
                        yield return method;
            }
        }
    }

    /// <summary>A method that reads as a statement block: it returns nothing and takes plain values.</summary>
    private static bool Eligible(IMethodSymbol method) =>
        method.MethodKind == MethodKind.Ordinary && method.ReturnsVoid && !method.IsGenericMethod &&
        !method.IsExtensionMethod && !method.IsVirtual && !method.IsAbstract && !method.IsOverride &&
        method.CanBeReferencedByName && !method.Name.StartsWith('_') &&
        !method.GetAttributes().Any(attribute => attribute.AttributeClass?.Name is
            "ObsoleteAttribute" or "EditorBrowsableAttribute" or "CompilerGeneratedAttribute") &&
        method.Parameters.All(parameter => parameter.RefKind == RefKind.None && !parameter.IsParams &&
            !parameter.Type.IsRefLikeType && parameter.Type.TypeKind is not (TypeKind.Pointer or
                TypeKind.FunctionPointer or TypeKind.Delegate or TypeKind.TypeParameter));

    /// <summary>
    /// Words from the method: "LookAt(x, y, z)" reads "look at x {x} y {y} z {z}"
    /// and "Warn(message)" reads "warn {message}": the first value needs no name
    /// unless it is an axis, the others are named so the sentence stays clear.
    /// </summary>
    internal static string AutomaticLabel(IMethodSymbol method)
    {
        var builder = new StringBuilder(Humanize(method.Name));
        for (var index = 0; index < method.Parameters.Length; ++index)
        {
            var name = method.Parameters[index].Name;
            var axis = name.Length == 1;
            if (index > 0 || axis) builder.Append(' ').Append(Humanize(name));
            builder.Append(" {").Append(name).Append('}');
        }
        return builder.ToString();
    }

    /// <summary>The first sentence of the method's documentation summary, when there is one.</summary>
    private static string Summary(IMethodSymbol method)
    {
        var xml = method.GetDocumentationCommentXml();
        if (string.IsNullOrWhiteSpace(xml)) return "";
        try
        {
            var summary = System.Xml.Linq.XElement.Parse(xml).Element("summary");
            if (summary is null) return "";
            var words = string.Concat(summary.Nodes().Select(node => node switch
            {
                System.Xml.Linq.XText text => text.Value,
                System.Xml.Linq.XElement element => element.Attribute("cref")?.Value.Split('.', ':').Last() ??
                    element.Attribute("name")?.Value ?? element.Value,
                _ => "",
            }));
            return string.Join(' ', words.Split((char[]?)null, StringSplitOptions.RemoveEmptyEntries));
        }
        catch (System.Xml.XmlException)
        {
            return "";
        }
    }

    // ─── One method as a block ─────────────────────────────────────────────

    /// <summary>
    /// The block for one method. <paramref name="diagnostics"/> is null for a
    /// method found without markup: one that cannot be a block is skipped
    /// quietly, since nobody asked for it.
    /// </summary>
    private static BlockTemplate? FromMethod(IMethodSymbol method, Options options, Scope scope,
        JsonArray? diagnostics)
    {
        var docId = method.GetDocumentationCommentId() ?? method.ToDisplayString();
        var label = options.Label;
        void Refuse(string code, string message) => diagnostics?.Add(new JsonObject
        {
            ["id"] = code, ["severity"] = "Warning", ["api"] = docId, ["message"] = message,
        });

        if (method.MethodKind != MethodKind.Ordinary || method.IsGenericMethod || method.IsExtensionMethod)
        {
            Refuse("Blocks.Library.UnsupportedMethod", "Only plain, non-generic methods can be blocks.");
            return null;
        }
        if (method.Parameters.Any(parameter => parameter.RefKind != RefKind.None || parameter.IsParams))
        {
            Refuse("Blocks.Library.UnsupportedParameter", "ref, out, in and params values cannot be block boxes.");
            return null;
        }

        var names = Placeholders(label);
        if (names is null) { Refuse("Blocks.Library.InvalidLabel", $"'{label}' has an unclosed {{ or an empty {{}}."); return null; }
        // One block for one job: a family's word goes where the label has {~}.
        var marked = label.Contains("{~}", StringComparison.Ordinal);
        if (marked != (options.Family.Length > 0) || options.Family.Length > 0 && options.Choice.Trim().Length == 0)
        {
            Refuse("Blocks.Library.InvalidFamily",
                "A block in a family needs Family, Choice and {~} in its label where the word goes.");
            return null;
        }
        var parameters = method.Parameters;
        foreach (var name in names)
        {
            if (parameters.All(parameter => parameter.Name != name))
            {
                Refuse("Blocks.Library.UnknownParameter", $"'{{{name}}}' in the label is not a parameter of {method.Name}.");
                return null;
            }
        }
        if (names.Distinct(StringComparer.Ordinal).Count() != names.Count)
        {
            Refuse("Blocks.Library.DuplicateParameter", "Each parameter can appear in the label once.");
            return null;
        }
        // Parameters left out of the label keep their default, so they must
        // have one and come after every parameter that is shown.
        var shown = parameters.TakeWhile(parameter => names.Contains(parameter.Name)).ToArray();
        if (shown.Length != names.Count || parameters.Skip(shown.Length).Any(parameter => !parameter.HasExplicitDefaultValue))
        {
            Refuse("Blocks.Library.HiddenParameter",
                "Show every parameter in the label, or leave out only trailing ones that have a default value.");
            return null;
        }

        var slots = names.Select(name => Slot(parameters.First(parameter => parameter.Name == name))).ToArray();
        var order = names.Select(name => Array.FindIndex(shown, parameter => parameter.Name == name)).ToArray();

        string code;
        string target;
        var authored = options.Code;
        if (authored.Length > 0)
        {
            code = AuthoredCode(authored, names, slots, out var error);
            if (error is not null) { Refuse("Blocks.Library.InvalidCode", error); return null; }
            target = CallTarget(code);
            if (target.Length == 0)
            {
                Refuse("Blocks.Library.InvalidCode", "Code must be one call statement, such as \"Log.Warn({message});\".");
                return null;
            }
            // The block shows a call by matching its arguments in order, so the
            // authored call must pass the shown parameters in parameter order.
            order = names.Select(name => PlaceholderPosition(authored, name)).ToArray();
            if (order.Any(position => position < 0))
            {
                Refuse("Blocks.Library.InvalidCode", "Code must use every value the label shows.");
                return null;
            }
            order = Ranks(order);
        }
        else
        {
            var receiver = Receiver(method, scope);
            if (receiver is null)
            {
                Refuse("Blocks.Library.NoReceiver",
                    $"Set Code on [SagaBlock] for {method.ContainingType.Name}.{method.Name}: no behavior property reaches it.");
                return null;
            }
            target = receiver.Length == 0 ? method.Name : receiver + "." + method.Name;
            var arguments = string.Join(", ", shown.Select(parameter =>
            {
                var slot = names.IndexOf(parameter.Name);
                return Argument(slots[slot].Kind, slot);
            }));
            code = target + "(" + arguments + ");";
        }

        // A question such as Physics.IsOnGround() reads as "if on the ground" with
        // a body: the C# is a plain if, so the block and the code stay one thing.
        // A command that only reports whether it worked, such as "go to sleep",
        // stays a command: only a label that asks, starting with "if", is a question.
        // With Code the block is the statement written there, as before.
        var question = options.Reported && authored.Length == 0 &&
            method.ReturnType.SpecialType == SpecialType.System_Boolean &&
            label.StartsWith("if ", StringComparison.OrdinalIgnoreCase);
        if (question)
        {
            if (order.Where((rank, index) => rank != index).Any())
            {
                Refuse("Blocks.Library.InvalidLabel",
                    "A block that asks a question shows its values in parameter order.");
                return null;
            }
            code = "if (" + code.TrimEnd(';') + ")\n{{\n}}";
        }

        var category = options.Category;
        if (!KnownCategories.Contains(category)) category = BehaviorBlocks.CategoryForCall(target);
        var level = options.Level;
        return new BlockTemplate(ApiPrefix + docId, category, label, target,
            question ? BlockTemplateShape.IfCall : BlockTemplateShape.Call, code, slots)
        {
            ArgumentOrder = order,
            Library = method.ContainingAssembly is ISourceAssemblySymbol ? "project" : method.ContainingAssembly?.Name ?? "",
            Level = level,
            Description = options.Description,
            DocumentationId = docId,
            Faster = options.Faster,
            Family = options.Family.Length == 0 ? "" : method.ContainingType.ToDisplayString() + "/" + options.Family,
            Choice = options.Choice.Trim(),
        };
    }

    // ─── A behavior's own functions ────────────────────────────────────────

    private static BlockTemplate? FromFunction(ClassDeclarationSyntax type, MethodDeclarationSyntax declaration,
        IMethodSymbol method)
    {
        if (declaration.Body is null && declaration.ExpressionBody is null) return null;
        if (method.IsOverride || method.IsStatic || method.IsGenericMethod || method.MethodKind != MethodKind.Ordinary)
            return null;
        if (declaration.AttributeLists.SelectMany(list => list.Attributes)
            .Any(attribute => attribute.Name.ToString() is "SagaAction" or "SagaActionAttribute"))
            return null;
        if (type.Members.OfType<MethodDeclarationSyntax>().Count(item => item.Identifier.Text == method.Name) != 1)
            return null;
        if (method.Parameters.Any(parameter => parameter.RefKind != RefKind.None || parameter.IsParams))
            return null;
        var words = Humanize(method.Name);
        var label = method.Parameters.Length == 0
            ? words
            : words + " " + string.Join(" ", method.Parameters.Select(parameter => "{" + parameter.Name + "}"));
        var slots = method.Parameters.Select(Slot).ToArray();
        var arguments = string.Join(", ", slots.Select((slot, index) => Argument(slot.Kind, index)));
        return new BlockTemplate(FunctionPrefix + type.Identifier.Text + "." + method.Name, BehaviorBlocks.Game, label,
            method.Name, BlockTemplateShape.Call, method.Name + "(" + arguments + ");", slots)
        {
            ArgumentOrder = Enumerable.Range(0, slots.Length).ToArray(),
            Library = "project",
            OwnerType = type.Identifier.Text,
            DocumentationId = method.GetDocumentationCommentId() ?? "",
        };
    }

    /// <summary>"AddScore" reads "add score"; "OpenDoor2" reads "open door 2".</summary>
    internal static string Humanize(string name)
    {
        var builder = new StringBuilder();
        for (var index = 0; index < name.Length; ++index)
        {
            var character = name[index];
            if (character == '_') { if (builder.Length > 0 && builder[^1] != ' ') builder.Append(' '); continue; }
            var boundary = index > 0 && (
                char.IsUpper(character) && (char.IsLower(name[index - 1]) || char.IsDigit(name[index - 1]) ||
                    index + 1 < name.Length && char.IsLower(name[index + 1]) && char.IsUpper(name[index - 1])) ||
                char.IsDigit(character) && char.IsLetter(name[index - 1]));
            if (boundary && builder.Length > 0 && builder[^1] != ' ') builder.Append(' ');
            builder.Append(char.ToLowerInvariant(character));
        }
        return builder.ToString().Trim();
    }

    // ─── Values ────────────────────────────────────────────────────────────

    private static BlockSlotTemplate Slot(IParameterSymbol parameter)
    {
        var type = parameter.Type;
        var kind = type.SpecialType switch
        {
            SpecialType.System_Single or SpecialType.System_Double or SpecialType.System_Decimal or
            SpecialType.System_Int16 or SpecialType.System_Int32 or SpecialType.System_Int64 or
            SpecialType.System_UInt16 or SpecialType.System_UInt32 or SpecialType.System_Byte => BlockSlotKind.Number,
            SpecialType.System_String => BlockSlotKind.Text,
            SpecialType.System_Boolean => BlockSlotKind.Toggle,
            _ when type.Name == "Color" && type.TypeKind == TypeKind.Struct => BlockSlotKind.Color,
            _ => BlockSlotKind.Expression,
        };
        return new BlockSlotTemplate(parameter.Name, kind, DefaultValue(parameter, kind));
    }

    private static string DefaultValue(IParameterSymbol parameter, BlockSlotKind kind)
    {
        if (parameter.HasExplicitDefaultValue && parameter.ExplicitDefaultValue is { } value)
        {
            switch (kind)
            {
            case BlockSlotKind.Number: return Convert.ToString(value, CultureInfo.InvariantCulture) ?? "0";
            case BlockSlotKind.Text: return value as string ?? "";
            case BlockSlotKind.Toggle: return value is true ? "true" : "false";
            }
        }
        return kind switch
        {
            BlockSlotKind.Number => "0",
            BlockSlotKind.Text => "",
            BlockSlotKind.Toggle => "true",
            BlockSlotKind.Color => "White",
            _ when parameter.Type.ToDisplayString() == "SagaEngine.Scripting.ScriptJson" => "Json",
            _ => parameter.Type.GetMembers("Zero").OfType<IPropertySymbol>().Any(member => member.IsStatic)
                ? parameter.Type.Name + ".Zero"
                : "default",
        };
    }

    // ─── Labels and code ───────────────────────────────────────────────────

    /// <summary>The {names} in a label, in order; null when a brace is unclosed or empty.</summary>
    internal static List<string>? Placeholders(string label)
    {
        var names = new List<string>();
        var start = 0;
        while (true)
        {
            var open = label.IndexOf('{', start);
            var stray = label.IndexOf('}', start);
            if (open < 0) return stray < 0 ? names : null;
            if (stray >= 0 && stray < open) return null;
            var close = label.IndexOf('}', open + 1);
            if (close < 0) return null;
            var name = label[(open + 1)..close].Trim();
            // {~} is where a family's word goes, not a parameter.
            if (name == "~") { start = close + 1; continue; }
            if (name.Length == 0 || !SyntaxFacts.IsValidIdentifier(name)) return null;
            names.Add(name);
            start = close + 1;
        }
    }

    /// <summary>A slot in a call: a color box holds a color name, so the C# reads Color.Name.</summary>
    private static string Argument(BlockSlotKind kind, int slot) =>
        (kind == BlockSlotKind.Color ? "Color." : "") + "{" + slot.ToString(CultureInfo.InvariantCulture) + "}";

    /// <summary>Authored code with {name} turned into the slot's {index}; other braces escaped.</summary>
    private static string AuthoredCode(string authored, IReadOnlyList<string> names, BlockSlotTemplate[] slots,
        out string? error)
    {
        error = null;
        var builder = new StringBuilder();
        for (var index = 0; index < authored.Length; ++index)
        {
            var character = authored[index];
            if (character == '{')
            {
                var close = authored.IndexOf('}', index + 1);
                var name = close < 0 ? "" : authored[(index + 1)..close].Trim();
                var slot = names.ToList().IndexOf(name);
                if (slot >= 0)
                {
                    var written = builder.ToString();
                    var prefixed = written.EndsWith("Color.", StringComparison.Ordinal);
                    builder.Append(slots[slot].Kind == BlockSlotKind.Color && !prefixed
                        ? Argument(BlockSlotKind.Color, slot)
                        : "{" + slot.ToString(CultureInfo.InvariantCulture) + "}");
                    index = close;
                    continue;
                }
                builder.Append("{{");
                continue;
            }
            builder.Append(character == '}' ? "}}" : character.ToString());
        }
        var code = builder.ToString().Trim();
        if (!code.EndsWith(';')) code += ";";
        var probe = string.Format(CultureInfo.InvariantCulture, code, names.Select(name => (object)name).ToArray());
        var statement = SyntaxFactory.ParseStatement(probe);
        if (statement.ContainsDiagnostics || statement.FullSpan.Length != probe.Length ||
            statement is not ExpressionStatementSyntax { Expression: InvocationExpressionSyntax })
            error = "Code must be one call statement, such as \"Log.Warn({message});\".";
        return code;
    }

    private static string CallTarget(string code)
    {
        var probe = string.Format(CultureInfo.InvariantCulture, code,
            Enumerable.Range(0, 32).Select(index => (object)("v" + index.ToString(CultureInfo.InvariantCulture))).ToArray());
        return SyntaxFactory.ParseStatement(probe) is ExpressionStatementSyntax { Expression: InvocationExpressionSyntax call }
            ? string.Concat(call.Expression.ToString().Where(c => !char.IsWhiteSpace(c)))
            : "";
    }

    private static int PlaceholderPosition(string authored, string name)
    {
        var position = authored.IndexOf("{" + name + "}", StringComparison.Ordinal);
        return position;
    }

    /// <summary>Positions turned into ranks: {40, 10, 25} becomes {2, 0, 1}.</summary>
    private static int[] Ranks(int[] positions)
    {
        var sorted = positions.OrderBy(position => position).ToList();
        return positions.Select(position => sorted.IndexOf(position)).ToArray();
    }

    // ─── Receivers ─────────────────────────────────────────────────────────

    /// <summary>
    /// What the call is written on: "" for a method of the behavior or its
    /// base, the type name for a static method, or the behavior property
    /// whose type declares the method ("Log" for ScriptLogger.Warn).
    /// </summary>
    private static string? Receiver(IMethodSymbol method, Scope context)
    {
        var owner = method.ContainingType;
        var scope = context.Chain;
        var behaviors = context.Behaviors;
        if (method.IsStatic)
            return owner.ToMinimalDisplayString(context.Model, context.Position);
        if (scope.Any(type => SymbolEqualityComparer.Default.Equals(type, owner)))
            return "";
        var properties = scope.SelectMany(type => type.GetMembers().OfType<IPropertySymbol>()
                .Where(property => !property.IsStatic && property.GetMethod is not null &&
                    (property.DeclaredAccessibility != Accessibility.Private ||
                     behaviors.Contains(type, SymbolEqualityComparer.Default)) &&
                    SymbolEqualityComparer.Default.Equals(property.Type, owner)))
            .Select(property => property.Name).Distinct(StringComparer.Ordinal).ToList();
        return properties.Count == 1 ? properties[0] : null;
    }

    private static bool InScope(INamedTypeSymbol owner, IReadOnlyList<INamedTypeSymbol> scope) =>
        scope.Contains(owner, SymbolEqualityComparer.Default);

    private static IReadOnlyList<INamedTypeSymbol> BaseChain(INamedTypeSymbol? type)
    {
        var chain = new List<INamedTypeSymbol>();
        for (var current = type; current is not null && current.SpecialType != SpecialType.System_Object;
             current = current.BaseType)
            chain.Add(current);
        return chain;
    }

    private static INamedTypeSymbol? FindScriptBase(Compilation compilation) =>
        compilation.GetTypeByMetadataName("SagaEngine.Scripting.SagaBehavior") ??
        compilation.GetSymbolsWithName("SagaBehavior", SymbolFilter.Type).OfType<INamedTypeSymbol>().FirstOrDefault();

    // ─── Walking symbols ───────────────────────────────────────────────────

    /// <summary>
    /// The project and the assemblies it references for its own sake, such as
    /// packages: not .NET itself, and not the assemblies this tool runs on.
    /// </summary>
    private static IEnumerable<IAssemblySymbol> LibraryAssemblies(Compilation compilation)
    {
        yield return compilation.Assembly;
        foreach (var reference in compilation.References)
        {
            if (compilation.GetAssemblyOrModuleSymbol(reference) is not IAssemblySymbol assembly) continue;
            if (reference is PortableExecutableReference { FilePath: { } path } && ToolAssemblies.Value.Contains(Path.GetFullPath(path)))
                continue;
            var name = assembly.Name;
            if (name is "mscorlib" or "netstandard" || name.StartsWith("System", StringComparison.Ordinal) ||
                name.StartsWith("Microsoft.", StringComparison.Ordinal))
                continue;
            yield return assembly;
        }
    }

    private static readonly Lazy<HashSet<string>> ToolAssemblies = new(() =>
        ((AppContext.GetData("TRUSTED_PLATFORM_ASSEMBLIES") as string) ?? "")
            .Split(Path.PathSeparator, StringSplitOptions.RemoveEmptyEntries)
            .Select(Path.GetFullPath)
            .ToHashSet(OperatingSystem.IsWindows() ? StringComparer.OrdinalIgnoreCase : StringComparer.Ordinal));

    private static IEnumerable<IMethodSymbol> Methods(INamespaceSymbol space)
    {
        foreach (var member in space.GetMembers())
        {
            if (member is INamespaceSymbol nested)
            {
                foreach (var method in Methods(nested)) yield return method;
            }
            else if (member is INamedTypeSymbol type)
            {
                foreach (var method in Methods(type)) yield return method;
            }
        }
    }

    private static IEnumerable<INamedTypeSymbol> Types(INamespaceSymbol space)
    {
        foreach (var member in space.GetMembers())
        {
            if (member is INamespaceSymbol nested)
            {
                foreach (var type in Types(nested)) yield return type;
            }
            else if (member is INamedTypeSymbol type)
            {
                yield return type;
                foreach (var inner in type.GetTypeMembers()) yield return inner;
            }
        }
    }

    private static IEnumerable<IMethodSymbol> Methods(INamedTypeSymbol type)
    {
        foreach (var member in type.GetMembers())
        {
            if (member is IMethodSymbol method) yield return method;
            else if (member is INamedTypeSymbol nested)
                foreach (var inner in Methods(nested)) yield return inner;
        }
    }
}
