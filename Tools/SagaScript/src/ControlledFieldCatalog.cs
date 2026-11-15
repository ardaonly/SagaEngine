// SPDX-License-Identifier: MPL-2.0

using System.Globalization;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json.Nodes;
using System.Text.RegularExpressions;
using Microsoft.CodeAnalysis;
using Microsoft.CodeAnalysis.CSharp;
using Microsoft.CodeAnalysis.CSharp.Syntax;

namespace SagaScript;

/// One constant whose initializer Blocks may replace with an exact source edit.
internal sealed record ControlledField(
    string FieldId,
    string Name,
    string ContainingSymbol,
    string ValueType,
    ExpressionSyntax Initializer)
{
    /// Initializer exactly as authored, including sign, suffix, and quotes.
    public string LiteralText => Initializer.ToString();

    /// Plain invariant value an editor control can show and send back.
    public string EditValue => ValueType switch
    {
        "String" => (string)((LiteralExpressionSyntax)Initializer).Token.Value!,
        "Single" or "Double" => LiteralText.TrimEnd('f', 'F', 'd', 'D'),
        _ => LiteralText,
    };
}

internal sealed class ControlledValueException(string message) : Exception(message);

/// The controlled-edit surface shared by the project worker's saved projection
/// and the language service's unsaved projection. It is derived from C# syntax
/// only: a constant field of a supported predefined type whose initializer is a
/// single plain literal. Every other declaration stays opaque to Blocks.
internal static partial class ControlledFieldCatalog
{
    public const string InitializerRole = "ConstantInitializerLiteral";
    public const string UnsupportedReason =
        "No constant with a supported literal initializer is declared in this source.";

    public static IReadOnlyList<ControlledField> Enumerate(SyntaxNode root)
    {
        var fields = new List<ControlledField>();
        foreach (var declaration in root.DescendantNodes().OfType<FieldDeclarationSyntax>())
        {
            if (!declaration.Modifiers.Any(SyntaxKind.ConstKeyword) ||
                declaration.Declaration.Type is not PredefinedTypeSyntax predefined ||
                declaration.Parent is not TypeDeclarationSyntax owner)
                continue;
            var valueType = predefined.Keyword.Kind() switch
            {
                SyntaxKind.BoolKeyword => "Boolean",
                SyntaxKind.IntKeyword => "Int32",
                SyntaxKind.FloatKeyword => "Single",
                SyntaxKind.DoubleKeyword => "Double",
                SyntaxKind.StringKeyword => "String",
                _ => "",
            };
            var containing = ContainingSymbol(owner);
            if (valueType.Length == 0 || containing.Length == 0) continue;
            foreach (var variable in declaration.Declaration.Variables)
            {
                if (variable.Initializer?.Value is not { } initializer ||
                    initializer.ContainsDiagnostics ||
                    !IsSupportedLiteral(valueType, initializer))
                    continue;
                var name = variable.Identifier.ValueText;
                fields.Add(new ControlledField(
                    $"field://{containing}/{name}/initializer", name, containing,
                    valueType, initializer));
            }
        }
        // An identity that is not unique in this source cannot address one edit.
        return fields.GroupBy(field => field.FieldId, StringComparer.Ordinal)
            .Where(group => group.Count() == 1).Select(group => group.Single())
            .OrderBy(field => field.Initializer.SpanStart).ToArray();
    }

    public static ControlledField? Find(SyntaxNode root, string fieldId) =>
        Enumerate(root).SingleOrDefault(field => field.FieldId == fieldId);

    /// Formats a requested value as the replacement literal for this field.
    public static string FormatReplacement(ControlledField field, JsonNode? value)
    {
        var text = value is JsonValue json && json.TryGetValue<string>(out var stringValue)
            ? stringValue
            : value?.ToJsonString() ?? "";
        switch (field.ValueType)
        {
        case "Boolean":
            if (bool.TryParse(text, out var boolean)) return boolean ? "true" : "false";
            throw new ControlledValueException("Value must be true or false.");
        case "Int32":
            if (int.TryParse(text, NumberStyles.AllowLeadingSign,
                    CultureInfo.InvariantCulture, out var integer))
                return integer.ToString(CultureInfo.InvariantCulture);
            throw new ControlledValueException("Value must be a 32-bit integer.");
        case "Single":
            if (float.TryParse(text, NumberStyles.Float, CultureInfo.InvariantCulture,
                    out var single) && float.IsFinite(single))
                return WithFraction(single.ToString("R", CultureInfo.InvariantCulture)) +
                    (field.LiteralText.EndsWith('F') ? "F" : "f");
            throw new ControlledValueException("Value must be a finite single-precision number.");
        case "Double":
            if (double.TryParse(text, NumberStyles.Float, CultureInfo.InvariantCulture,
                    out var real) && double.IsFinite(real))
                return WithFraction(real.ToString("R", CultureInfo.InvariantCulture)) +
                    (field.LiteralText.EndsWith('D') ? "D" :
                        field.LiteralText.EndsWith('d') ? "d" : "");
            throw new ControlledValueException("Value must be a finite double-precision number.");
        case "String":
            if (value is JsonValue stringJson && stringJson.TryGetValue<string>(out var content))
                return SymbolDisplay.FormatLiteral(content, quote: true);
            throw new ControlledValueException("Value must be a string.");
        default:
            throw new ControlledValueException("Field type is not a controlled edit surface.");
        }
    }

    public static (int StartByte, int EndByte, string Checksum) ByteSpan(
        string source, ControlledField field)
    {
        var startByte = Encoding.UTF8.GetByteCount(source.AsSpan(0, field.Initializer.SpanStart));
        var bytes = Encoding.UTF8.GetBytes(field.LiteralText);
        return (startByte, startByte + bytes.Length,
            "sha256:" + Convert.ToHexString(SHA256.HashData(bytes)).ToLowerInvariant());
    }

    private static bool IsSupportedLiteral(string valueType, ExpressionSyntax initializer)
    {
        var literal = initializer;
        if (initializer is PrefixUnaryExpressionSyntax negative &&
            negative.IsKind(SyntaxKind.UnaryMinusExpression) &&
            valueType is "Int32" or "Single" or "Double")
        {
            // The sign belongs to the literal only when nothing separates them.
            if (negative.OperatorToken.HasTrailingTrivia) return false;
            literal = negative.Operand;
        }
        if (literal is not LiteralExpressionSyntax token) return false;
        var text = token.Token.Text;
        return valueType switch
        {
            "Boolean" => token.IsKind(SyntaxKind.TrueLiteralExpression) ||
                token.IsKind(SyntaxKind.FalseLiteralExpression),
            "Int32" => token.IsKind(SyntaxKind.NumericLiteralExpression) &&
                token.Token.Value is int && DecimalInteger().IsMatch(text),
            // An integer literal is a valid initializer for a real-typed constant.
            "Single" => token.IsKind(SyntaxKind.NumericLiteralExpression) &&
                ((token.Token.Value is float && SingleLiteral().IsMatch(text)) ||
                 (token.Token.Value is int && DecimalInteger().IsMatch(text))),
            "Double" => token.IsKind(SyntaxKind.NumericLiteralExpression) &&
                ((token.Token.Value is double && DoubleLiteral().IsMatch(text)) ||
                 (token.Token.Value is int && DecimalInteger().IsMatch(text))),
            // Verbatim, raw, and interpolated strings keep their authored form.
            "String" => token.IsKind(SyntaxKind.StringLiteralExpression) &&
                token.Token.IsKind(SyntaxKind.StringLiteralToken) &&
                text.StartsWith('"') && !text.StartsWith("\"\"\"", StringComparison.Ordinal),
            _ => false,
        };
    }

    private static string ContainingSymbol(TypeDeclarationSyntax owner)
    {
        var parts = new List<string>();
        for (SyntaxNode? node = owner; node is not null; node = node.Parent)
        {
            switch (node)
            {
            case TypeDeclarationSyntax type:
                // Generic owners have no single source-stable display identity here.
                if (type.TypeParameterList is not null) return "";
                parts.Add(type.Identifier.ValueText);
                break;
            case BaseNamespaceDeclarationSyntax scope:
                parts.Add(scope.Name.ToString());
                break;
            }
        }
        parts.Reverse();
        return string.Join('.', parts);
    }

    private static string WithFraction(string number) =>
        number.Contains('.') || number.Contains('E') || number.Contains('e')
            ? number : number + ".0";

    [GeneratedRegex("^[0-9]+$")]
    private static partial Regex DecimalInteger();

    [GeneratedRegex(@"^[0-9]+(\.[0-9]+)?([eE][+-]?[0-9]+)?[fF]$")]
    private static partial Regex SingleLiteral();

    [GeneratedRegex(@"^[0-9]+(\.[0-9]+)?([eE][+-]?[0-9]+)?[dD]?$")]
    private static partial Regex DoubleLiteral();
}
