// SPDX-License-Identifier: MPL-2.0

using System.Text;
using System.Text.Json.Nodes;
using System.Text.RegularExpressions;
using System.Xml;
using System.Xml.Linq;
using SagaProjectKit.Core;

namespace SagaPackager;

internal static partial class UiContentCompiler
{
    private static string Source(Resource item) => item.Cooked is { } bytes
        ? Encoding.UTF8.GetString(bytes) : File.ReadAllText(item.SourcePath);

    private static string Location(Resource item, XElement element) =>
        $"{item.ProjectRelativePath}:{((IXmlLineInfo)element).LineNumber}";

    // Validate the same relative links RmlUi will follow. Only declared resources
    // can be opened. Templates remain native RML in the immutable generation.
    private static void ValidateResourceAuthority(IReadOnlyList<Resource> documents,
        IReadOnlyList<Resource> templates, IReadOnlyList<Resource> styles, IReadOnlyList<Resource> images,
        HashSet<string> targets, IReadOnlyList<JsonNode> text, IReadOnlyList<JsonNode> labels,
        string projectRoot, List<ProjectDiagnostic> diagnostics)
    {
        var files = new Dictionary<string, Resource>(StringComparer.Ordinal);
        var markup = new Dictionary<Resource, XElement>();
        var referenced = new HashSet<Resource>();
        var buttons = new HashSet<string>(StringComparer.Ordinal);
        var templateNames = new HashSet<string>(StringComparer.Ordinal);
        foreach (var file in documents.Concat(templates).Concat(styles).Concat(images))
        {
            if (!files.TryAdd(file.SourcePath, file))
                diagnostics.Add(Error("UI.Source.DuplicateResource", file.ProjectRelativePath,
                    "A UI path may only be declared once."));
        }
        foreach (var file in documents.Concat(templates))
        {
            try
            {
                using var input = XmlReader.Create(new StringReader(Source(file)),
                    new XmlReaderSettings { DtdProcessing = DtdProcessing.Prohibit });
                var root = XElement.Load(input, LoadOptions.SetLineInfo);
                if (templates.Contains(file))
                {
                    var name = (string?)root.Attribute("name");
                    if (root.Name != "template" || string.IsNullOrWhiteSpace(name) ||
                        !templateNames.Add(name) || root.Element("body") == null)
                        diagnostics.Add(Error("UI.Source.TemplateInvalid", Location(file, root),
                            "Expected a named template with a body and a unique name."));
                    if (root.Attribute("content") is { } slot &&
                        root.Element("body")?.Descendants().Count(e => (string?)e.Attribute("id") == slot.Value) != 1)
                        diagnostics.Add(Error("UI.Source.TemplateSlotInvalid", Location(file, root),
                            "Template content must identify one insertion point."));
                }
                if (root.Descendants("style").Any())
                    diagnostics.Add(Error("UI.Source.InlineStyleForbidden", file.ProjectRelativePath,
                        "Runtime RML must use verified external RCSS resources."));
                markup[file] = root;
            }
            catch (Exception e) when (e is IOException or XmlException)
            {
                diagnostics.Add(Error("UI.Source.DocumentInvalid", file.ProjectRelativePath, e.Message));
            }
        }

        foreach (var document in documents)
        {
            var visiting = new HashSet<Resource>();
            var imported = new HashSet<Resource>();
            var names = new Dictionary<string, Resource>(StringComparer.Ordinal);
            var sheets = new HashSet<Resource>();
            var ids = new HashSet<string>(StringComparer.Ordinal);
            var remaining = 4096;
            Visit(document);
            InspectInstances(document);
            ValidateTheme(sheets, diagnostics);

            void Visit(Resource file)
            {
                if (imported.Contains(file) || !markup.TryGetValue(file, out var root)) return;
                visiting.Add(file);
                foreach (var node in root.Descendants().Where(e => e.Name == "link" || e.Name == "img"))
                {
                    var type = node.Name == "img" ? "image" : (string?)node.Attribute("type");
                    var link = (string?)node.Attribute(type == "image" ? "src" : "href") ?? "";
                    var location = Location(file, node);
                    if (string.IsNullOrWhiteSpace(link) || Path.IsPathRooted(link) || link.Contains(':') ||
                        !IsContained(projectRoot, Path.GetFullPath(link, Path.GetDirectoryName(file.SourcePath)!)))
                    {
                        diagnostics.Add(Error("UI.Source.PathInvalid", location, "Invalid UI resource path " + link));
                        continue;
                    }
                    var path = Path.GetFullPath(link, Path.GetDirectoryName(file.SourcePath)!);
                    if (type == "image")
                    {
                        if (!images.Any(image => Path.ChangeExtension(image.SourcePath, ".dds") == path))
                            diagnostics.Add(Error("UI.Source.ImageUndeclared", location,
                                "Undeclared cooked image " + link));
                        continue;
                    }
                    files.TryGetValue(path, out var child);
                    if (type == "text/rcss" && child != null && styles.Contains(child))
                    {
                        sheets.Add(child);
                        referenced.Add(child);
                    }
                    else if (type == "text/template" && child != null && templates.Contains(child))
                    {
                        if (visiting.Contains(child) || visiting.Count >= 64)
                        {
                            diagnostics.Add(Error("UI.Source.TemplateCycle", location,
                                "Cyclic or excessively deep template dependency " + link));
                            continue;
                        }
                        referenced.Add(child);
                        if (markup.TryGetValue(child, out var template) && template.Attribute("name") is { } name)
                            names[name.Value] = child;
                        Visit(child);
                    }
                    else
                        diagnostics.Add(Error(type == "text/template" ? "UI.Source.TemplateUndeclared" :
                            "UI.Source.StylesheetUndeclared", location, "Undeclared UI dependency " + link));
                }
                visiting.Remove(file);
                imported.Add(file);
            }

            // A template declaration is shared. IDs belong to the resulting document.
            void InspectInstances(Resource file)
            {
                if (!markup.TryGetValue(file, out var root) || root.Element("body") is not { } body) return;
                if (!visiting.Add(file) || visiting.Count > 64 || --remaining < 0)
                {
                    diagnostics.Add(Error("UI.Source.TemplateCycle", Location(file, root),
                        "Recursive or excessive template expansion."));
                    return;
                }
                foreach (var element in body.DescendantsAndSelf())
                {
                    if (remaining < 0) break;
                    var use = element.Name == "template" ? (string?)element.Attribute("src") ?? "" :
                        element == body ? (string?)element.Attribute("template") : null;
                    if (use != null)
                    {
                        if (names.TryGetValue(use, out var referencedTemplate)) InspectInstances(referencedTemplate);
                        else diagnostics.Add(Error("UI.Source.TemplateMissing", Location(file, element),
                            "No linked template named " + use));
                    }
                    if (element.Attribute("id") is not { } id) continue;
                    var key = $"{document.Record["documentId"]}/{id.Value}";
                    if (!ids.Add(id.Value))
                        diagnostics.Add(Error("UI.Source.DuplicateTarget", Location(file, element),
                            "Duplicate UI target " + key + ". Put instance IDs on the calling document."));
                    if (element.HasElements || element.Name.LocalName is "input" or "progress" or "img" ||
                        (string?)root.Attribute("content") == id.Value) continue;
                    targets.Add(key);
                    if (element.Name == "button") buttons.Add(key);
                }
                visiting.Remove(file);
            }
        }
        var used = text.Select(item => $"{item["documentId"]}/{item["elementId"]}")
            .ToHashSet(StringComparer.Ordinal);
        foreach (var label in labels)
        {
            var key = $"{label["documentId"]}/{label["elementId"]}";
            if (!targets.Contains(key) || !used.Add(key) ||
                (label["activateOnClick"]?.GetValue<bool>() == true && !buttons.Contains(key)))
                diagnostics.Add(Error("UI.Source.ClickTargetInvalid", key,
                    "Input labels require unique targets. A clickable label must own a leaf button."));
        }
        foreach (var item in styles.Concat(templates))
            if (!referenced.Contains(item))
                diagnostics.Add(Error(styles.Contains(item) ? "UI.Source.StylesheetUnreferenced" :
                    "UI.Source.TemplateUnreferenced", item.ProjectRelativePath, "Unreferenced UI resource."));
    }

    // Resolve only the presence of required names per document. RmlUi owns
    // selector matching, cascade, value parsing and optional var() fallbacks.
    private static void ValidateTheme(IEnumerable<Resource> styles, List<ProjectDiagnostic> diagnostics)
    {
        var definitions = new HashSet<string>(StringComparer.Ordinal);
        var uses = new List<(string Name, string Location)>();
        foreach (var file in styles)
        {
            var source = Source(file);
            foreach (Match match in Regex.Matches(source,
                """(?s)/\*.*?\*/|"(?:\\.|[^"\\])*"|'(?:\\.|[^'\\])*'|(?<def>--[\w-]+)\s*:\s*(?=[^;\s}])|var\(\s*(?<use>--[\w-]+)\s*\)"""))
            {
                if (match.Groups["def"].Success) definitions.Add(match.Groups["def"].Value);
                if (match.Groups["use"].Success)
                    uses.Add((match.Groups["use"].Value,
                        $"{file.ProjectRelativePath}:{source.AsSpan(0, match.Index).Count('\n') + 1}"));
            }
        }
        foreach (var (name, location) in uses.Distinct())
            if (!definitions.Contains(name))
                diagnostics.Add(Error("UI.Source.ThemeValueMissing", location,
                    "Required theme property is missing " + name));
    }
}
