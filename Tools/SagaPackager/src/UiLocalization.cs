// SPDX-License-Identifier: MPL-2.0
using System.Text.Json;
using System.Text.Json.Nodes;
using SagaProjectKit.Core;

namespace SagaPackager;

internal static partial class UiContentCompiler
{
    // Translation keys identify existing text leaves. Input and state targets retain
    // their original binding and only override its format for the selected language.
    private static JsonNode? Localization(JsonElement root, string path, HashSet<string> targets,
        List<JsonNode> text, List<JsonNode> labels, List<ProjectDiagnostic> diagnostics)
    {
        if (!root.TryGetProperty("localization", out var catalog)) return null;
        void Invalid(string key, string reason) =>
            diagnostics.Add(Error("UI.Source.LocalizationInvalid", path + "#localization/" + key, reason));
        if (catalog.ValueKind != JsonValueKind.Object ||
            !catalog.TryGetProperty("defaultLanguage", out var language) ||
            language.ValueKind != JsonValueKind.String || string.IsNullOrWhiteSpace(language.GetString()) ||
            !catalog.TryGetProperty("messages", out var messages) ||
            messages.ValueKind != JsonValueKind.Object || !messages.EnumerateObject().Any())
        {
            Invalid("", "Expected defaultLanguage and a non-empty messages object.");
            return null;
        }
        RejectUnknown(catalog, path + "#localization", ["defaultLanguage", "messages"], diagnostics);
        static string Target(JsonNode binding) => $"{binding["documentId"]}/{binding["elementId"]}";
        var keys = new HashSet<string>(StringComparer.Ordinal);
        foreach (var entry in messages.EnumerateObject())
        {
            if (!keys.Add(entry.Name) || !targets.Contains(entry.Name) ||
                entry.Value.ValueKind != JsonValueKind.Object ||
                !entry.Value.TryGetProperty(language.GetString()!, out _))
            {
                Invalid(entry.Name, "Expected a unique documentId/elementId text target with a default translation.");
                continue;
            }
            var data = text.FirstOrDefault(binding => Target(binding) == entry.Name);
            var token = data != null ? "value" : labels.Any(b => Target(b) == entry.Name) ? "label" : "";
            var numeric = data?["valueType"]?.ToString() is "Int32" or "Double";
            var locales = new HashSet<string>(StringComparer.Ordinal);
            foreach (var translation in entry.Value.EnumerateObject())
                if (!locales.Add(translation.Name) || string.IsNullOrWhiteSpace(translation.Name) ||
                    translation.Value.ValueKind != JsonValueKind.String ||
                    !ValidMessage(translation.Value.GetString()!, token, numeric))
                    Invalid(entry.Name + "/" + translation.Name, "Invalid translation or binding parameter.");
        }
        return diagnostics.Any(item => item.Severity == "Error") ? null : JsonNode.Parse(catalog.GetRawText());
    }

    private static bool ValidMessage(string pattern, string name, bool numeric)
    {
        if (string.IsNullOrWhiteSpace(pattern)) return false;
        var found = false;
        for (var index = 0; index < pattern.Length; ++index)
        {
            if (pattern[index] == '}') return false;
            if (pattern[index] != '{') continue;
            var end = pattern.IndexOf('}', index + 1);
            if (end < 0 || name.Length == 0) return false;
            var token = pattern[(index + 1)..end];
            if (token != name)
            {
                if (!numeric || !token.StartsWith("value:", StringComparison.Ordinal) || token.Contains('{'))
                    return false;
                var spec = token[6..];
                if (spec != "duration")
                {
                    var forms = spec.Split('|');
                    if (forms.Length != 2 || forms.Any(string.IsNullOrWhiteSpace)) return false;
                }
            }
            found = true;
            index = end;
        }
        return name.Length == 0 || found;
    }
}
