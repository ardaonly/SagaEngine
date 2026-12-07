// SPDX-License-Identifier: MPL-2.0
// BehaviorIdentity.cs
// The behavior module id a project behavior gets from its class name, so
// creators never write one. [SagaBehaviorModule] still overrides it for a
// behavior that must keep its id across renames.

using System.Globalization;
using System.Text;

namespace SagaScript;

internal static class BehaviorIdentity
{
    public const string ProjectPrefix = "behavior://project/";

    /// <summary>
    /// <c>StarterArena.DoorController</c> becomes
    /// <c>behavior://project/starter-arena.door-controller</c>.
    /// </summary>
    public static string FromClassName(string fullTypeName)
    {
        var body = string.Join('.', fullTypeName.Split('.', StringSplitOptions.RemoveEmptyEntries)
            .Select(Kebab).Where(segment => segment.Length > 0));
        // A name with no Latin letters at all still needs a stable, valid id.
        if (body.Length == 0)
            body = "behavior-" + Convert.ToHexStringLower(
                System.Security.Cryptography.SHA256.HashData(Encoding.UTF8.GetBytes(fullTypeName)))[..12];
        return ProjectPrefix + body;
    }

    private static string Kebab(string identifier)
    {
        var ascii = Ascii(identifier);
        var builder = new StringBuilder(ascii.Length + 8);
        for (var index = 0; index < ascii.Length; ++index)
        {
            var current = ascii[index];
            if (!char.IsAsciiLetterOrDigit(current))
            {
                AppendDash(builder);
                continue;
            }
            if (char.IsAsciiLetterUpper(current) && index > 0)
            {
                var previous = ascii[index - 1];
                var nextIsLower = index + 1 < ascii.Length && char.IsAsciiLetterLower(ascii[index + 1]);
                if (char.IsAsciiLetterLower(previous) || char.IsAsciiDigit(previous) ||
                    (char.IsAsciiLetterUpper(previous) && nextIsLower))
                    AppendDash(builder);
            }
            builder.Append(char.ToLowerInvariant(current));
        }
        return builder.ToString().Trim('-');
    }

    private static void AppendDash(StringBuilder builder)
    {
        if (builder.Length > 0 && builder[^1] != '-') builder.Append('-');
    }

    /// <summary>Drops accents so a class named <c>Kapı</c> or <c>Işık</c> still gets a readable id.</summary>
    private static string Ascii(string identifier)
    {
        var builder = new StringBuilder(identifier.Length);
        foreach (var character in identifier.Normalize(NormalizationForm.FormD))
        {
            if (CharUnicodeInfo.GetUnicodeCategory(character) == UnicodeCategory.NonSpacingMark) continue;
            builder.Append(character switch
            {
                'ı' => 'i',
                'İ' => 'I',
                _ => character,
            });
        }
        return builder.ToString();
    }
}
