// SPDX-License-Identifier: MPL-2.0

using System.Text.Json;
using System.Text.Json.Nodes;
using SagaProjectKit.Core;

namespace SagaPackager;

/// <summary>Validates and atomically publishes the vendor-neutral runtime UI set.</summary>
internal static partial class UiContentCompiler
{
    private const string ToolVersion = PackageCompatibility.RuntimeVersion;
    private static readonly HashSet<string> SupportedKinds =
        ["ui-config", "rml", "rcss", "font", "image"];

    public static JsonObject? Compile(ProjectLoadResult load, string outputRoot,
        List<ProjectDiagnostic> diagnostics)
    {
        var manifest = load.Manifest!;
        if (manifest.UiDocuments.Count == 0) return null;

        foreach (var reference in manifest.UiDocuments)
        {
            if (!SupportedKinds.Contains(reference.Kind))
                diagnostics.Add(Error("UI.Source.KindUnsupported", reference.Path,
                    $"Unsupported UI source kind: {reference.Kind}."));
        }
        var configs = manifest.UiDocuments.Where(item => item.Kind == "ui-config").ToArray();
        if (configs.Length != 1)
        {
            diagnostics.Add(Error("UI.Source.ConfigCountInvalid", "uiDocuments",
                "Exactly one ui-config reference is required by runtime.ui-set v1."));
            return null;
        }

        var configPath = Path.GetFullPath(Path.Combine(load.ProjectRoot, configs[0].Path));
        JsonDocument source;
        try { source = JsonDocument.Parse(File.ReadAllBytes(configPath)); }
        catch (Exception exception) when (exception is IOException or JsonException)
        {
            diagnostics.Add(Error("UI.Source.ParseFailed", configs[0].Path, exception.Message));
            return null;
        }
        using (source)
        {
            var root = source.RootElement;
            var sourceSchema = root.TryGetProperty("schemaVersion", out var schema) &&
                schema.ValueKind == JsonValueKind.Number ? schema.GetInt32() : -1;
            RejectUnknown(root, configPath, sourceSchema == 2
                ? ["schemaVersion", "screenId", "documents", "stylesheets", "fonts", "images",
                   "textBindings", "inputLabelBindings", "progressBindings", "localization", "templates"]
                : ["schemaVersion", "screenId", "documents", "stylesheets", "fonts", "images", "prompts"],
                diagnostics);
            if (sourceSchema is not (1 or 2))
                diagnostics.Add(Error("UI.Source.SchemaVersionUnsupported", configs[0].Path,
                    "UI source schemaVersion must be 1 or 2."));
            var screenId = RequiredString(root, "screenId", configs[0].Path, diagnostics);
            if (screenId != configs[0].Id)
                diagnostics.Add(Error("UI.Source.ScreenIdMismatch", configs[0].Path,
                    "screenId must match the ui-config project reference id."));

            var documents = Resources(root, "documents", ["documentId", "path"],
                configPath, load.ProjectRoot, manifest.UiDocuments, diagnostics,
                allowVisibility: sourceSchema == 2);
            var templates = sourceSchema == 2 && root.TryGetProperty("templates", out _)
                ? Resources(root, "templates", ["path"], configPath, load.ProjectRoot, manifest.UiDocuments, diagnostics)
                : [];
            var styles = Resources(root, "stylesheets", ["path"],
                configPath, load.ProjectRoot, manifest.UiDocuments, diagnostics);
            var fonts = Resources(root, "fonts", ["family", "path"],
                configPath, load.ProjectRoot, manifest.UiDocuments, diagnostics);
            var images = root.TryGetProperty("images", out _)
                ? Resources(root, "images", ["path"], configPath, load.ProjectRoot, manifest.UiDocuments, diagnostics)
                : [];
            var prompts = sourceSchema == 1 ? Prompts(root, configPath, diagnostics) : [];
            var textBindings = sourceSchema == 2
                ? TypedBindings(root, "textBindings", configPath, diagnostics) : [];
            var inputLabelBindings = sourceSchema == 2
                ? InputLabelBindings(root, configPath, diagnostics) : [];
            var progressBindings = sourceSchema == 2
                ? ProgressBindings(root, configPath, documents, textBindings, inputLabelBindings, diagnostics) : [];
            if (sourceSchema == 2)
                DocumentVisibility(root, documents, configPath, diagnostics);
            if (documents.Count == 0 || styles.Count == 0 || fonts.Count == 0 ||
                (sourceSchema == 1 && prompts.Count == 0) ||
                (sourceSchema == 2 && textBindings.Count == 0))
                diagnostics.Add(Error("UI.Source.RequiredCollectionEmpty", configs[0].Path,
                    "runtime.ui-set requires documents, stylesheets, fonts, and text bindings."));
            var targets = new HashSet<string>(StringComparer.Ordinal);
            ValidateResourceAuthority(documents, templates, styles, images, targets, textBindings,
                inputLabelBindings, load.ProjectRoot, diagnostics);
            var localization = sourceSchema == 2
                ? Localization(root, configPath, targets, textBindings, inputLabelBindings, diagnostics) : null;
            if (diagnostics.Any(item => item.Severity == "Error" &&
                    (item.Code.StartsWith("UI.", StringComparison.Ordinal) ||
                     item.Code == "Project.Reference.Missing"))) return null;

            var sourceRecords = manifest.UiDocuments.OrderBy(item => item.Id, StringComparer.Ordinal)
                .Select(reference =>
                {
                    var path = Path.Combine(load.ProjectRoot, reference.Path);
                    return new JsonObject
                    {
                        ["id"] = reference.Id,
                        ["kind"] = reference.Kind,
                        ["path"] = reference.Path.Replace('\\', '/'),
                        ["sourceHash"] = CanonicalJson.HashFile(path),
                    };
                }).ToArray();
            var aggregateDescriptor = new JsonObject
            {
                ["projectId"] = manifest.ProjectId,
                ["screenId"] = screenId,
                ["sources"] = new JsonArray(sourceRecords.Select(item => (JsonNode)item).ToArray()),
                ["tool"] = "sagapack",
                ["toolVersion"] = ToolVersion,
            };
            var shared = templates.Concat(styles).Where(item => item.Cooked != null).ToArray();
            if (shared.Length != 0)
                aggregateDescriptor["components"] = new JsonArray(shared.Select(item => (JsonNode)new JsonObject
                {
                    ["path"] = item.ProjectRelativePath, ["hash"] = item.Hash,
                }).ToArray());
            var aggregateHash = CanonicalJson.Hash(CanonicalJson.Serialize(aggregateDescriptor));
            var generationId = aggregateHash[7..];

            AddPublishedPaths(documents, generationId);
            AddPublishedPaths(templates, generationId);
            AddPublishedPaths(styles, generationId);
            AddPublishedPaths(fonts, generationId);
            AddPublishedPaths(images, generationId);
            if (!PublishGeneration(outputRoot, generationId,
                    documents.Concat(templates).Concat(styles).Concat(fonts).Concat(images).ToArray(), diagnostics)) return null;

            var payload = new JsonObject
            {
                ["aggregateManifestHash"] = aggregateHash,
                ["documents"] = new JsonArray(documents.Select(item => (JsonNode)item.Record).ToArray()),
                ["fonts"] = new JsonArray(fonts.Select(item => (JsonNode)item.Record).ToArray()),
                ["prompts"] = new JsonArray(prompts.Select(item => item.DeepClone()).ToArray()),
                ["schemaVersion"] = sourceSchema,
                ["screenId"] = screenId,
                ["stylesheets"] = new JsonArray(styles.Select(item => (JsonNode)item.Record).ToArray()),
                ["textBindings"] = new JsonArray(
                    textBindings.Select(item => item.DeepClone()).ToArray()),
                ["inputLabelBindings"] = new JsonArray(
                    inputLabelBindings.Select(item => item.DeepClone()).ToArray()),
                ["tool"] = new JsonObject { ["name"] = "sagapack", ["version"] = ToolVersion },
            };
            if (sourceSchema == 1)
            {
                payload.Remove("schemaVersion");
                payload.Remove("textBindings");
                payload.Remove("inputLabelBindings");
            }
            if (templates.Count > 0)
                payload["templates"] = new JsonArray(templates.Select(item => (JsonNode)item.Record).ToArray());
            if (images.Count > 0)
                payload["images"] = new JsonArray(images.Select(item => (JsonNode)item.Record).ToArray());
            if (localization is not null) payload["localization"] = localization;
            if (progressBindings.Count > 0)
                payload["progressBindings"] = new JsonArray(progressBindings.ToArray());
            var contentHash = CanonicalJson.Hash(CanonicalJson.Serialize(payload));
            var artifact = new JsonObject
            {
                ["artifactId"] = screenId,
                ["artifactType"] = "runtime.ui-set",
                ["contentHash"] = contentHash,
                ["cooker"] = new JsonObject { ["name"] = "sagapack", ["version"] = ToolVersion },
                ["dependencies"] = new JsonArray(),
                ["payload"] = payload,
                ["provenance"] = new JsonObject { ["configSourceHash"] = CanonicalJson.HashFile(configPath) },
                ["schemaVersion"] = sourceSchema,
                ["sourceHash"] = aggregateHash,
            };
            PublishSelector(outputRoot, generationId, aggregateHash, contentHash, screenId);
            return artifact;
        }
    }

    /// <summary>
    /// The UI files the engine brings, written as "@saga/…": the mark
    /// template, the shared rows, the values panel with its font, which
    /// shows the values a creator chose to watch while playing, and the UI
    /// package's screen, menu, talk box, bars and buttons.
    /// </summary>
    private static readonly HashSet<(string Property, string Path)> SharedComponents =
    [
        ("templates", "@saga/mark.rml"),
        ("stylesheets", "@saga/rows.rcss"),
        ("documents", "@saga/values.rml"),
        ("stylesheets", "@saga/values.rcss"),
        ("fonts", "@saga/DejaVuSans.ttf"),
        ("documents", "@saga/ui.rml"),
        ("documents", "@saga/ui-menu.rml"),
        ("documents", "@saga/ui-button-1.rml"),
        ("documents", "@saga/ui-button-2.rml"),
        ("documents", "@saga/ui-button-3.rml"),
        ("documents", "@saga/ui-button-4.rml"),
        ("documents", "@saga/ui-talk.rml"),
        ("documents", "@saga/ui-bar-1.rml"),
        ("documents", "@saga/ui-bar-2.rml"),
        ("documents", "@saga/ui-bar-3.rml"),
        ("stylesheets", "@saga/ui.rcss"),
    ];

    /// <summary>The documentId each shared document must have, so its screen state has one name.</summary>
    private static readonly Dictionary<string, string> SharedDocuments = new(StringComparer.Ordinal)
    {
        ["@saga/values.rml"] = "saga.values",
        ["@saga/ui.rml"] = "saga.ui",
        ["@saga/ui-menu.rml"] = "saga.ui.menu",
        ["@saga/ui-button-1.rml"] = "saga.ui.button-1",
        ["@saga/ui-button-2.rml"] = "saga.ui.button-2",
        ["@saga/ui-button-3.rml"] = "saga.ui.button-3",
        ["@saga/ui-button-4.rml"] = "saga.ui.button-4",
        ["@saga/ui-talk.rml"] = "saga.ui.talk",
        ["@saga/ui-bar-1.rml"] = "saga.ui.bar-1",
        ["@saga/ui-bar-2.rml"] = "saga.ui.bar-2",
        ["@saga/ui-bar-3.rml"] = "saga.ui.bar-3",
    };

    private sealed record Resource(JsonObject Record, string SourcePath,
        string ProjectRelativePath, string Extension, string Hash, byte[]? Cooked = null);

    private static List<Resource> Resources(JsonElement root, string property,
        IReadOnlyList<string> allowed, string configPath, string projectRoot,
        IReadOnlyList<ProjectReference> references, List<ProjectDiagnostic> diagnostics,
        bool allowVisibility = false)
    {
        var result = new List<Resource>();
        if (!root.TryGetProperty(property, out var array) || array.ValueKind != JsonValueKind.Array)
        {
            diagnostics.Add(Error("UI.Source.CollectionMissing", configPath + "#" + property,
                property + " must be an array."));
            return result;
        }
        var configDirectory = Path.GetDirectoryName(configPath)!;
        foreach (var item in array.EnumerateArray())
        {
            var accepted = allowVisibility
                ? allowed.Concat(["visibility"]).ToArray() : allowed;
            RejectUnknown(item, configPath + "#" + property, accepted, diagnostics);
            var relative = RequiredString(item, "path", configPath + "#" + property, diagnostics);
            var sourcePath = Path.GetFullPath(Path.Combine(configDirectory, relative));
            if (relative.StartsWith("@saga/", StringComparison.Ordinal))
            {
                if (!SharedComponents.Contains((property, relative)))
                {
                    diagnostics.Add(Error("UI.Source.ComponentUnknown", relative, "Unknown shared UI component."));
                    continue;
                }
                var name = Path.GetFileName(relative);
                using var stream = typeof(UiContentCompiler).Assembly.GetManifestResourceStream("Saga.UI." + name)!;
                using var buffer = new MemoryStream();
                stream.CopyTo(buffer);
                var bytes = buffer.ToArray();
                var componentHash = CanonicalJson.Hash(bytes);
                var shared = new JsonObject { ["sourceId"] = "saga." + name, ["hash"] = componentHash };
                foreach (var field in allowed.Where(field => field != "path"))
                    shared[field] = RequiredString(item, field, configPath + "#" + property, diagnostics);
                if (property == "documents" && shared["documentId"]?.GetValue<string>() != SharedDocuments[relative])
                    diagnostics.Add(Error("UI.Source.ComponentInvalid", relative,
                        "The documentId of " + relative + " is " + SharedDocuments[relative] + "."));
                result.Add(new Resource(shared,
                    sourcePath, Path.GetRelativePath(projectRoot, sourcePath).Replace('\\', '/'),
                    Path.GetExtension(name), componentHash, bytes));
                continue;
            }
            if (!IsContained(projectRoot, sourcePath) || !File.Exists(sourcePath))
            {
                diagnostics.Add(Error("UI.Source.ResourceMissing", relative,
                    "UI resource must exist below the project root."));
                continue;
            }
            var projectRelative = Path.GetRelativePath(projectRoot, sourcePath).Replace('\\', '/');
            var matchingReference = references.SingleOrDefault(reference =>
                string.Equals(reference.Path.Replace('\\', '/'), projectRelative, StringComparison.Ordinal));
            if (matchingReference is null)
            {
                diagnostics.Add(Error("UI.Source.ResourceUnreferenced", projectRelative,
                    "Every runtime UI resource must be named by uiDocuments."));
                continue;
            }
            if (property == "templates" && (matchingReference.Kind != "rml" ||
                Path.GetExtension(relative) != ".rml"))
            {
                diagnostics.Add(Error("UI.Source.TemplateInvalid", relative, "Declare templates as RML resources."));
                continue;
            }
            byte[]? cooked = null;
            if (property == "images")
            {
                if (matchingReference.Kind != "image" ||
                    !sourcePath.EndsWith(".png", StringComparison.OrdinalIgnoreCase))
                {
                    diagnostics.Add(Error("UI.Source.ImageInvalid", relative, "Declare an image reference to a PNG."));
                    continue;
                }
                projectRelative = Path.ChangeExtension(projectRelative, ".dds");
                if (result.Any(other => string.Equals(other.ProjectRelativePath, projectRelative,
                                                      StringComparison.OrdinalIgnoreCase)))
                {
                    diagnostics.Add(Error("UI.Source.ImageDuplicate", relative, "Duplicate cooked UI image path."));
                    continue;
                }
                try { cooked = UiImageCooker.Cook(sourcePath); }
                catch (Exception ex) when (ex is InvalidDataException or IOException or UnauthorizedAccessException)
                {
                    diagnostics.Add(Error("UI.Source.ImageInvalid", relative, ex.Message));
                    continue;
                }
            }
            var hash = cooked is null ? CanonicalJson.HashFile(sourcePath) : CanonicalJson.Hash(cooked);
            var record = new JsonObject
            {
                ["hash"] = hash,
                ["sourceId"] = matchingReference.Id,
            };
            foreach (var name in allowed.Where(name => name != "path"))
                record[name] = RequiredString(item, name, configPath + "#" + property, diagnostics);
            result.Add(new Resource(record, sourcePath, projectRelative,
                Path.GetExtension(projectRelative).ToLowerInvariant(), hash, cooked));
        }
        return result;
    }

    private static List<JsonNode> Prompts(JsonElement root, string path,
        List<ProjectDiagnostic> diagnostics)
    {
        var result = new List<JsonNode>();
        var fields = new[] {"actionId", "behaviorId", "elementId", "entityId", "falseLabel",
            "stateKey", "trueLabel", "visibility"};
        if (!root.TryGetProperty("prompts", out var prompts) || prompts.ValueKind != JsonValueKind.Array)
        {
            diagnostics.Add(Error("UI.Source.PromptsMissing", path, "prompts must be an array."));
            return result;
        }
        foreach (var prompt in prompts.EnumerateArray())
        {
            RejectUnknown(prompt, path + "#prompts", fields, diagnostics);
            foreach (var field in fields) RequiredString(prompt, field, path + "#prompts", diagnostics);
            if (prompt.TryGetProperty("visibility", out var visibility) && visibility.GetString() != "Always")
                diagnostics.Add(Error("UI.Source.VisibilityUnsupported", path,
                    "Interaction prompt visibility must be Always."));
            result.Add(JsonNode.Parse(prompt.GetRawText())!);
        }
        return result;
    }

    private static List<JsonNode> TypedBindings(JsonElement root, string property,
        string path, List<ProjectDiagnostic> diagnostics)
    {
        var result = new List<JsonNode>();
        var fields = new[] {"behaviorId", "documentId", "elementId", "entityId",
            "format", "stateKey", "valueType"};
        if (!root.TryGetProperty(property, out var bindings) ||
            bindings.ValueKind != JsonValueKind.Array) return result;
        foreach (var binding in bindings.EnumerateArray())
        {
            RejectUnknown(binding, path + "#" + property, fields, diagnostics);
            foreach (var field in fields)
                RequiredString(binding, field, path + "#" + property, diagnostics);
            if (binding.TryGetProperty("valueType", out var valueType) &&
                valueType.GetString() is not ("Bool" or "Int32" or "Double" or "String"))
                diagnostics.Add(Error("UI.Source.ValueTypeUnsupported", path,
                    "Typed UI binding valueType is unsupported."));
            result.Add(JsonNode.Parse(binding.GetRawText())!);
        }
        return result;
    }

    private static List<JsonNode> ProgressBindings(JsonElement root, string path,
        IReadOnlyList<Resource> documents, List<JsonNode> text, List<JsonNode> labels,
        List<ProjectDiagnostic> diagnostics)
    {
        const string property = "progressBindings";
        var result = new List<JsonNode>();
        if (!root.TryGetProperty(property, out var bindings)) return result;
        path += "#" + property;
        if (bindings.ValueKind != JsonValueKind.Array)
        {
            diagnostics.Add(Error("UI.Source.ProgressBindingsInvalid", path, "Expected an array."));
            return result;
        }
        var fields = new[] {"behaviorId", "documentId", "elementId", "entityId", "stateKey"};
        var targets = text.Concat(labels).Select(item =>
            (item["documentId"]?.ToString(), item["elementId"]?.ToString())).ToHashSet();
        var owner = text.FirstOrDefault()?["entityId"]?.ToString();
        foreach (var item in bindings.EnumerateArray())
        {
            RejectUnknown(item, path, fields, diagnostics);
            if (item.ValueKind != JsonValueKind.Object) continue;
            var values = fields.ToDictionary(name => name,
                name => RequiredString(item, name, path, diagnostics));
            var document = values["documentId"];
            if (!documents.Any(d => d.Record["documentId"]?.ToString() == document) ||
                values["entityId"] != owner || !targets.Add((document, values["elementId"])))
                diagnostics.Add(Error("UI.Source.ProgressTargetInvalid", path,
                    "Progress requires a declared document, the UI state entity and a unique target."));
            result.Add(JsonNode.Parse(item.GetRawText())!);
        }
        return result;
    }

    private static List<JsonNode> InputLabelBindings(JsonElement root, string path,
        List<ProjectDiagnostic> diagnostics)
    {
        var result = new List<JsonNode>();
        var fields = new[] {"actionId", "documentId", "elementId", "format"};
        if (!root.TryGetProperty("inputLabelBindings", out var bindings) ||
            bindings.ValueKind != JsonValueKind.Array) return result;
        foreach (var binding in bindings.EnumerateArray())
        {
            RejectUnknown(binding, path + "#inputLabelBindings", [.. fields, "activateOnClick"], diagnostics);
            if (binding.ValueKind != JsonValueKind.Object) continue;
            if (binding.TryGetProperty("activateOnClick", out var click) &&
                click.ValueKind is not (JsonValueKind.True or JsonValueKind.False))
            {
                diagnostics.Add(Error("UI.Source.ClickInvalid", path, "activateOnClick must be boolean."));
                continue;
            }
            foreach (var field in fields)
                RequiredString(binding, field, path + "#inputLabelBindings", diagnostics);
            result.Add(JsonNode.Parse(binding.GetRawText())!);
        }
        return result;
    }

    private static void DocumentVisibility(JsonElement root,
        IReadOnlyList<Resource> documents, string path,
        List<ProjectDiagnostic> diagnostics)
    {
        var sourceDocuments = root.GetProperty("documents").EnumerateArray().ToArray();
        for (var index = 0; index < Math.Min(sourceDocuments.Length, documents.Count); ++index)
        {
            var source = sourceDocuments[index];
            RejectUnknown(source, path + "#documents",
                ["documentId", "path", "visibility"], diagnostics);
            if (!source.TryGetProperty("visibility", out var visibility) ||
                visibility.ValueKind != JsonValueKind.Object)
            {
                diagnostics.Add(Error("UI.Source.VisibilityMissing", path,
                    "Schema 2 documents require typed visibility."));
                continue;
            }
            RejectUnknown(visibility, path + "#documents#visibility",
                ["behaviorId", "entityId", "stateKey", "valueType", "equalsAny"],
                diagnostics);
            foreach (var field in new[] {"behaviorId", "entityId", "stateKey", "valueType"})
                RequiredString(visibility, field, path + "#documents#visibility", diagnostics);
            if (visibility.GetProperty("valueType").GetString() != "String" ||
                !visibility.TryGetProperty("equalsAny", out var equalsAny) ||
                equalsAny.ValueKind != JsonValueKind.Array || equalsAny.GetArrayLength() == 0 ||
                equalsAny.EnumerateArray().Any(item =>
                    item.ValueKind != JsonValueKind.String ||
                    string.IsNullOrWhiteSpace(item.GetString())))
                diagnostics.Add(Error("UI.Source.VisibilityInvalid", path,
                    "Document visibility requires String equalsAny values."));
            documents[index].Record["visibility"] =
                JsonNode.Parse(visibility.GetRawText());
        }
    }

    private static void AddPublishedPaths(IEnumerable<Resource> resources, string generationId)
    {
        foreach (var resource in resources)
            resource.Record["path"] =
                $"ui/generations/{GenerationPaths.DirectoryName(generationId)}/resources/{resource.ProjectRelativePath}";
    }

    private static bool PublishGeneration(string outputRoot, string generationId,
        IReadOnlyList<Resource> resources, List<ProjectDiagnostic> diagnostics)
    {
        var uiRoot = Path.Combine(Path.GetFullPath(outputRoot), "ui");
        var destination = Path.Combine(uiRoot, "generations", GenerationPaths.DirectoryName(generationId));
        var staging = Path.Combine(uiRoot, ".staging", Guid.NewGuid().ToString("N"));
        try
        {
            if (Directory.Exists(destination))
            {
                foreach (var resource in resources)
                {
                    var existing = Path.Combine(destination, "resources",
                        resource.ProjectRelativePath);
                    if (!File.Exists(existing) || CanonicalJson.HashFile(existing) != resource.Hash)
                        throw new InvalidDataException("Existing immutable UI generation does not match its resource hashes.");
                }
                return true;
            }
            foreach (var resource in resources)
            {
                var published = Path.Combine(staging, "resources",
                    resource.ProjectRelativePath);
                Directory.CreateDirectory(Path.GetDirectoryName(published)!);
                if (resource.Cooked is { } cooked) File.WriteAllBytes(published, cooked);
                else File.Copy(resource.SourcePath, published);
            }
            Directory.CreateDirectory(Path.GetDirectoryName(destination)!);
            Directory.Move(staging, destination);
            return true;
        }
        catch (Exception exception) when (exception is IOException or UnauthorizedAccessException)
        {
            diagnostics.Add(Error("UI.Publish.GenerationFailed", outputRoot, exception.Message));
            return false;
        }
        finally
        {
            if (Directory.Exists(staging)) Directory.Delete(staging, recursive: true);
        }
    }

    private static void PublishSelector(string outputRoot, string generationId,
        string aggregateHash, string artifactHash, string screenId)
    {
        var root = Path.Combine(Path.GetFullPath(outputRoot), "ui");
        Directory.CreateDirectory(root);
        var selector = new JsonObject
        {
            ["aggregateManifestHash"] = aggregateHash,
            ["artifactContentHash"] = artifactHash,
            ["generationId"] = generationId,
            ["schemaVersion"] = 1,
            ["screenId"] = screenId,
            ["tool"] = "sagapack",
            ["toolVersion"] = ToolVersion,
        };
        var temporary = Path.Combine(root, $"current.{Guid.NewGuid():N}.tmp");
        File.WriteAllBytes(temporary, CanonicalJson.Serialize(selector));
        File.Move(temporary, Path.Combine(root, "current.json"), overwrite: true);
    }

    private static bool IsContained(string root, string path)
    {
        var normalizedRoot = Path.GetFullPath(root).TrimEnd(Path.DirectorySeparatorChar) + Path.DirectorySeparatorChar;
        return Path.GetFullPath(path).StartsWith(normalizedRoot, StringComparison.Ordinal);
    }

    private static string RequiredString(JsonElement value, string name, string path,
        List<ProjectDiagnostic> diagnostics)
    {
        if (!value.TryGetProperty(name, out var property) || property.ValueKind != JsonValueKind.String ||
            string.IsNullOrWhiteSpace(property.GetString()))
        {
            diagnostics.Add(Error("UI.Source.StringRequired", path + "#" + name,
                name + " must be a non-empty string."));
            return "";
        }
        return property.GetString()!;
    }

    private static void RejectUnknown(JsonElement value, string path, IReadOnlyList<string> allowed,
        List<ProjectDiagnostic> diagnostics)
    {
        if (value.ValueKind != JsonValueKind.Object)
        {
            diagnostics.Add(Error("UI.Source.ObjectRequired", path, "Expected an object."));
            return;
        }
        foreach (var property in value.EnumerateObject().Where(item => !allowed.Contains(item.Name)))
            diagnostics.Add(Error("UI.Source.UnknownField", path + "#" + property.Name,
                "Unknown field: " + property.Name + "."));
    }

    private static ProjectDiagnostic Error(string code, string path, string message) => new()
    {
        Code = code,
        Path = path.Replace('\\', '/'),
        Message = message,
    };
}
