// SPDX-License-Identifier: MPL-2.0

using System.Text.Json;
using SagaProjectKit.Core;

namespace SagaPackager;

internal sealed record PackageModuleCatalogEntry
{
    public string PackageId { get; init; } = "";
    public string Version { get; init; } = "";
    public string Module { get; init; } = "";
    public bool Enabled { get; init; }
    public string RuntimeReadiness { get; init; } = "";
    [System.Text.Json.Serialization.JsonIgnore(Condition =
        System.Text.Json.Serialization.JsonIgnoreCondition.WhenWritingNull)]
    public string? LocalSourceHash { get; init; }
    public IReadOnlyList<string> ArtifactKinds { get; init; } = [];
    public IReadOnlyList<string> ApiSurfaces { get; init; } = [];
    public IReadOnlyList<string> BlocksSurfaces { get; init; } = [];
    // Discovery metadata only. Never publish disabled modules to the palette.
    public IReadOnlyList<string> PreviewBlockApiIds { get; init; } = [];
    public IReadOnlyList<string> Capabilities { get; init; } = [];
    // The built-in packages this one builds on, and those that brought it
    // into the project. Omitted when there are none.
    [System.Text.Json.Serialization.JsonIgnore(Condition =
        System.Text.Json.Serialization.JsonIgnoreCondition.WhenWritingNull)]
    public IReadOnlyList<string>? DependsOn { get; init; }
    [System.Text.Json.Serialization.JsonIgnore(Condition =
        System.Text.Json.Serialization.JsonIgnoreCondition.WhenWritingNull)]
    public IReadOnlyList<string>? RequiredBy { get; init; }
    // Project code packages describe themselves. Built-in rows omit these.
    [System.Text.Json.Serialization.JsonIgnore(Condition =
        System.Text.Json.Serialization.JsonIgnoreCondition.WhenWritingNull)]
    public string? Level { get; init; }
    [System.Text.Json.Serialization.JsonIgnore(Condition =
        System.Text.Json.Serialization.JsonIgnoreCondition.WhenWritingNull)]
    public string? Namespace { get; init; }
    [System.Text.Json.Serialization.JsonIgnore(Condition =
        System.Text.Json.Serialization.JsonIgnoreCondition.WhenWritingNull)]
    public string? DisplayName { get; init; }
    [System.Text.Json.Serialization.JsonIgnore(Condition =
        System.Text.Json.Serialization.JsonIgnoreCondition.WhenWritingNull)]
    public string? Description { get; init; }
    [System.Text.Json.Serialization.JsonIgnore(Condition =
        System.Text.Json.Serialization.JsonIgnoreCondition.WhenWritingNull)]
    public string? Example { get; init; }
    // How many public commands the module adds to scripts. Unknown for
    // project code packages until their source is compiled.
    [System.Text.Json.Serialization.JsonIgnore(Condition =
        System.Text.Json.Serialization.JsonIgnoreCondition.WhenWritingNull)]
    public int? Commands { get; init; }
    public string License { get; init; } = "";
    public string Trust { get; init; } = "";
    public string Origin { get; init; } = "";
    public bool Offline { get; init; } = true;
}

internal sealed record PackageInspectionReport
{
    public int SchemaVersion { get; init; } = 1;
    public string Tool { get; init; } = "sagapack";
    public string Command { get; init; } = "inspect";
    public string Status { get; init; } = "Failed";
    public bool Offline { get; init; } = true;
    public string ProjectId { get; init; } = "";
    public string ProjectHash { get; init; } = "";
    public string IntentHash { get; init; } = "";
    public string GraphHash { get; init; } = "";
    public string GenerationId { get; init; } = "";
    public string GenerationHash { get; init; } = "";
    public string GenerationManifestHash { get; init; } = "";
    public IReadOnlyList<PackageModuleCatalogEntry> Modules { get; init; } = [];
    public IReadOnlyList<ProjectDiagnostic> Diagnostics { get; init; } = [];
}

internal static class PackageInspectionService
{
    public static PackageInspectionReport Inspect(string projectInput,
        string engineRoot, string lockPath, string generatedOutputRoot,
        string runtimeBridgePath, string projectRoot = "")
    {
        var verification = PackageResolutionService.Verify(projectInput,
            engineRoot, lockPath, runtimeBridgePath, generatedOutputRoot,
            projectRoot);
        var graph = PackageResolutionService.BuildGraph(projectInput,
            engineRoot, runtimeBridgePath, projectRoot);
        var diagnostics = verification.Diagnostics.ToList();
        var modules = new List<PackageModuleCatalogEntry>();
        if (verification.Status == "Passed" && (!graph.Passed ||
            graph.Lock.GraphHash != verification.GraphHash ||
            graph.Lock.ProjectHash != verification.ProjectHash ||
            graph.RuntimeBridge.Hash != verification.RuntimeBridgeHash))
            diagnostics.Add(new ProjectDiagnostic
            {
                Code = "Package.Inspect.InputsChanged", Path = projectInput,
                Message = "Package inputs changed during inspection.",
            });
        var distributionRoot = Path.Combine(ResolveEngineRoot(engineRoot),
            "Engine", "Distribution");
        var packageRoot = Path.Combine(distributionRoot, "Packages");
        if (Directory.Exists(packageRoot))
        {
            foreach (var manifestPath in Directory.GetFiles(packageRoot,
                         "package.json", SearchOption.AllDirectories)
                         .OrderBy(item => item, StringComparer.Ordinal))
            {
                try
                {
                    var manifest = JsonSerializer.Deserialize<BuiltinPackageManifest>(
                        File.ReadAllBytes(manifestPath),
                        CanonicalJson.SerializerOptions)
                        ?? throw new InvalidOperationException(
                            "Package manifest is empty.");
                    if (manifest.SchemaVersion != 1 ||
                        manifest.Trust != "TrustedEngineDistribution" ||
                        manifest.License != "MPL-2.0")
                        throw new InvalidOperationException(
                            "Available built-in package metadata is not trusted MPL-2.0 schema v1.");
                    foreach (var module in manifest.Modules
                                 .OrderBy(item => item, StringComparer.Ordinal))
                    {
                        var locked = graph.Lock.Packages.FirstOrDefault(package =>
                            package.PackageId == manifest.PackageId &&
                            package.Version == manifest.Version);
                        var enabled = locked is not null &&
                            locked.Modules.Contains(module, StringComparer.Ordinal);
                        var artifacts = manifest.Artifacts.Where(artifact =>
                            string.IsNullOrWhiteSpace(artifact.Module) ||
                            artifact.Module == module).ToArray();
                        var surfaces = new List<string>();
                        var blocks = new List<string>();
                        var preview = new SortedSet<string>(StringComparer.Ordinal);
                        var capabilities = new HashSet<string>(
                            StringComparer.Ordinal);
                        var readiness = new HashSet<string>(
                            StringComparer.Ordinal);
                        var commands = 0;
                        foreach (var artifact in artifacts.Where(item =>
                                     item.Kind == "apiSurface"))
                        {
                            var descriptorPath = Path.Combine(
                                distributionRoot, artifact.Path);
                            using var descriptor = JsonDocument.Parse(
                                File.ReadAllBytes(descriptorPath));
                            var root = descriptor.RootElement;
                            var surface = root.GetProperty("surfaceId")
                                .GetString() ?? "";
                            surfaces.Add(surface);
                            readiness.Add(root.GetProperty("runtimeReadiness")
                                .GetString() ?? "");
                            foreach (var api in root.GetProperty("apis")
                                         .EnumerateArray())
                            {
                                capabilities.Add(api.GetProperty("capability")
                                    .GetString() ?? "");
                                if (api.TryGetProperty("visibility", out var shown) &&
                                    shown.GetString() == "Public" &&
                                    api.GetProperty("capability").GetString() is not ("Raw" or "Internal") &&
                                    (api.GetProperty("apiId").GetString() ?? "").Contains('.'))
                                    commands++;
                                if (api.GetProperty("blockProjection").GetString() != "Supported")
                                    continue;
                                if (enabled) blocks.Add(surface);
                                if (api.TryGetProperty("visibility", out var visibility) &&
                                    visibility.GetString() == "Public" &&
                                    api.TryGetProperty("apiId", out var id) &&
                                    id.GetString() is { Length: > 0 } apiId)
                                    preview.Add(apiId);
                            }
                        }
                        modules.Add(new PackageModuleCatalogEntry
                        {
                            PackageId = manifest.PackageId,
                            Version = manifest.Version,
                            Module = module,
                            Enabled = enabled,
                            RuntimeReadiness = string.Join("+",
                                readiness.OrderBy(item => item,
                                    StringComparer.Ordinal)),
                            ArtifactKinds = artifacts.Select(item => item.Kind)
                                .Distinct(StringComparer.Ordinal)
                                .OrderBy(item => item, StringComparer.Ordinal)
                                .ToArray(),
                            ApiSurfaces = surfaces.Distinct(StringComparer.Ordinal)
                                .OrderBy(item => item, StringComparer.Ordinal)
                                .ToArray(),
                            BlocksSurfaces = blocks.Distinct(StringComparer.Ordinal)
                                .OrderBy(item => item, StringComparer.Ordinal)
                                .ToArray(),
                            PreviewBlockApiIds = preview.ToArray(),
                            Commands = commands,
                            Capabilities = capabilities.OrderBy(item => item,
                                StringComparer.Ordinal).ToArray(),
                            DependsOn = manifest.Dependencies.Count == 0 ? null
                                : manifest.Dependencies.Select(item => item.PackageId)
                                    .Order(StringComparer.Ordinal).ToArray(),
                            RequiredBy = enabled ? locked!.RequiredBy : null,
                            License = manifest.License,
                            Trust = manifest.Trust,
                            Origin = manifest.Origin,
                        });
                    }
                }
                catch (Exception exception) when (exception is IOException or
                                                   JsonException or
                                                   InvalidOperationException)
                {
                    diagnostics.Add(new ProjectDiagnostic
                    {
                        Code = "Package.Inspect.DistributionInvalid",
                        Path = ProjectLoader.Normalize(manifestPath),
                        Message = exception.Message,
                    });
                }
            }
        }
        else
        {
            diagnostics.Add(new ProjectDiagnostic
            {
                Code = "Package.Inspect.DistributionMissing",
                Path = ProjectLoader.Normalize(packageRoot),
                Message = "Engine package distribution is missing.",
            });
        }

        if (!diagnostics.Any(item => item.Severity == "Error"))
            AppendLocalLibraries(graph, modules, diagnostics);

        var generationId = "";
        var generationHash = "";
        var generationManifestHash = "";
        try
        {
            using var current = JsonDocument.Parse(File.ReadAllBytes(Path.Combine(
                generatedOutputRoot, "manifests", "current.json")));
            generationId = current.RootElement.GetProperty("generationId")
                .GetString() ?? "";
            generationHash = current.RootElement.GetProperty("generationHash")
                .GetString() ?? "";
            generationManifestHash = current.RootElement.GetProperty(
                "generationManifestHash").GetString() ?? "";
        }
        catch (Exception exception) when (exception is IOException or
                                           JsonException or KeyNotFoundException)
        {
            diagnostics.Add(new ProjectDiagnostic
            {
                Code = "Package.Inspect.GenerationInvalid",
                Path = ProjectLoader.Normalize(generatedOutputRoot),
                Message = exception.Message,
            });
        }
        var sorted = diagnostics.OrderByDescending(item =>
                item.Severity == "Error")
            .ThenBy(item => item.Code, StringComparer.Ordinal)
            .ThenBy(item => item.Path, StringComparer.Ordinal)
            .ThenBy(item => item.Message, StringComparer.Ordinal).ToArray();
        return new PackageInspectionReport
        {
            Status = sorted.Any(item => item.Severity == "Error")
                ? "Failed" : "Passed",
            ProjectId = graph.Lock.ProjectId,
            ProjectHash = graph.Lock.ProjectHash,
            IntentHash = graph.Lock.IntentHash,
            GraphHash = graph.Lock.GraphHash,
            GenerationId = generationId,
            GenerationHash = generationHash,
            GenerationManifestHash = generationManifestHash,
            Modules = modules.OrderBy(item => item.PackageId,
                    StringComparer.Ordinal)
                .ThenBy(item => item.Module, StringComparer.Ordinal).ToArray(),
            Diagnostics = sorted,
        };
    }

    private static void AppendLocalLibraries(VerifiedPackageGraph graph,
        List<PackageModuleCatalogEntry> modules, List<ProjectDiagnostic> diagnostics)
    {
        var seen = modules.Select(item => item.PackageId).ToHashSet(StringComparer.Ordinal);
        void Append(LocalDataPackage library)
        {
            var package = library.Package;
            if (!seen.Add(package.PackageId)) return;
            foreach (var id in library.AvailableModules)
                modules.Add(new PackageModuleCatalogEntry
                {
                    PackageId = package.PackageId, Version = package.Version, Module = id,
                    Enabled = library.Selected.ContainsKey(id), Trust = package.Trust,
                    License = package.License, Origin = package.SourceIdentity,
                    RuntimeReadiness = "DataOnly", LocalSourceHash = package.SourceHash,
                    ArtifactKinds = ["localData"],
                });
        }

        void Warn(string path, string message) => diagnostics.Add(new ProjectDiagnostic
        {
            Severity = "Warning", Code = "Package.Inspect.LocalSkipped",
            Path = path, Message = message,
        });

        // Pinned packages have already passed lock verification. Always show them,
        // even if enumeration fails. A removed dependency must still be
        // discoverable by the candidate inspector and by Undo.
        void AppendCode(LocalCodePackage code)
        {
            var package = code.Package;
            if (!seen.Add(package.PackageId)) return;
            foreach (var module in code.Modules)
                modules.Add(new PackageModuleCatalogEntry
                {
                    PackageId = package.PackageId, Version = package.Version, Module = module.Id,
                    Enabled = package.Modules.Contains(module.Id, StringComparer.Ordinal),
                    Trust = package.Trust, License = package.License, Origin = package.SourceIdentity,
                    RuntimeReadiness = "SourceBacked", LocalSourceHash = package.SourceHash,
                    ArtifactKinds = ["managedSource"], Capabilities = code.Permissions,
                    Level = module.Level, Namespace = module.Namespace,
                    DisplayName = code.DisplayName,
                    Description = module.Description.Length > 0 ? module.Description : code.Description,
                    Example = module.Example,
                });
        }

        void AppendAny(string projectRoot, string id)
        {
            if (LocalDataPackage.IsCode(projectRoot, id))
                AppendCode(LocalCodePackage.Discover(projectRoot, id));
            else
                Append(LocalDataPackage.Discover(projectRoot, id));
        }

        foreach (var library in graph.LocalData) Append(library);
        foreach (var code in graph.LocalCode) AppendCode(code);
        var root = graph.Project.ProjectRoot;
        var folder = new DirectoryInfo(Path.Combine(root, "Packages"));
        if (!folder.Exists) return;
        try
        {
            if ((folder.Attributes & FileAttributes.ReparsePoint) != 0)
            {
                Warn("Packages", "Linked package directories are not inspected.");
                return;
            }
            // Report rows and diagnostics are sorted once, after discovery.
            foreach (var dir in folder.EnumerateDirectories())
            {
                if (seen.Contains(dir.Name)) continue;
                var path = $"Packages/{dir.Name}/package.json";
                try
                {
                    if ((dir.Attributes & FileAttributes.ReparsePoint) != 0)
                    {
                        Warn(path, "Linked package directories are not inspected.");
                        continue;
                    }
                    if (!File.Exists(Path.Combine(dir.FullName, "package.json"))) continue;
                    AppendAny(root, dir.Name);
                }
                catch (Exception exception) when (exception is IOException or InvalidDataException or
                    JsonException or UnauthorizedAccessException or InvalidOperationException)
                {
                    Warn(path, exception.Message);
                }
            }
        }
        catch (Exception exception) when (exception is IOException or UnauthorizedAccessException)
        {
            Warn("Packages", exception.Message);
        }
    }

    private static string ResolveEngineRoot(string input)
    {
        if (!string.IsNullOrWhiteSpace(input))
            return Path.GetFullPath(input);
        var cursor = new DirectoryInfo(Directory.GetCurrentDirectory());
        while (cursor is not null)
        {
            if (Directory.Exists(Path.Combine(cursor.FullName,
                    "Engine", "Distribution")))
                return cursor.FullName;
            cursor = cursor.Parent;
        }
        return Directory.GetCurrentDirectory();
    }
}
