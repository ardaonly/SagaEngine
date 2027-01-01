// SPDX-License-Identifier: MPL-2.0

using System.Reflection.Metadata;
using System.Reflection.PortableExecutable;
using System.Text.Json;
using System.Text.Json.Nodes;
using System.Text.RegularExpressions;
using SagaProjectKit.Core;

namespace SagaPackager;

internal sealed record BuiltinPackageManifest
{
    public int SchemaVersion { get; init; }
    public string PackageId { get; init; } = "";
    public string Version { get; init; } = "";
    public string Trust { get; init; } = "";
    public string License { get; init; } = "";
    public string Origin { get; init; } = "";
    public IReadOnlyList<string> Modules { get; init; } = [];
    public IReadOnlyList<BuiltinArtifact> Artifacts { get; init; } = [];
    // Other built-in packages this one builds on. A project that adds this
    // package gets them too, with at least the listed modules.
    public IReadOnlyList<BuiltinDependency> Dependencies { get; init; } = [];
}

internal sealed record BuiltinDependency
{
    public string PackageId { get; init; } = "";
    public IReadOnlyList<string> Modules { get; init; } = [];
}

internal sealed record BuiltinArtifact
{
    public string ArtifactId { get; init; } = "";
    public string Kind { get; init; } = "";
    public string Module { get; init; } = "";
    public string Path { get; init; } = "";
}

internal sealed record LockedArtifact
{
    public string ArtifactId { get; init; } = "";
    public string Kind { get; init; } = "";
    public string DistributionPath { get; init; } = "";
    public string ArtifactHash { get; init; } = "";
    public string ResolvedAssemblyLogicalPath { get; init; } = "";
    public string TargetFramework { get; init; } = "";
    public string RuntimeCompatibility { get; init; } = "";
    public string Trust { get; init; } = "";
}

internal sealed record LockedPackage
{
    public string PackageId { get; init; } = "";
    public string Version { get; init; } = "";
    public string SourceIdentity { get; init; } = "";
    public string SourceHash { get; init; } = "";
    public string Trust { get; init; } = "";
    public string License { get; init; } = "";
    public string Origin { get; init; } = "";
    public IReadOnlyList<string> Modules { get; init; } = [];
    public IReadOnlyList<LockedArtifact> Artifacts { get; init; } = [];
    // The packages that brought this one into the project, in ordinal order.
    // Omitted when the project asked for it alone, so existing locks stay
    // byte-compatible.
    [System.Text.Json.Serialization.JsonIgnore(Condition =
        System.Text.Json.Serialization.JsonIgnoreCondition.WhenWritingNull)]
    public IReadOnlyList<string>? RequiredBy { get; init; }
}

internal sealed record SagaPackageLock
{
    public int SchemaVersion { get; init; } = PackageCompatibility.LockSchemaVersion;
    public string EngineVersion { get; init; } = PackageCompatibility.RuntimeVersion;
    public string ProjectId { get; init; } = "";
    public string ProjectHash { get; init; } = "";
    public string IntentHash { get; init; } = "";
    public string GraphHash { get; init; } = "";
    public IReadOnlyList<LockedPackage> Packages { get; init; } = [];
}

internal sealed record PackageResolutionReport
{
    public int SchemaVersion { get; init; } = 1;
    public string Tool { get; init; } = "sagapack";
    public string Command { get; init; } = "resolve";
    public string Status { get; init; } = "Failed";
    public string ProjectId { get; init; } = "";
    public string ProjectHash { get; init; } = "";
    public string IntentHash { get; init; } = "";
    public string GraphHash { get; init; } = "";
    public string RuntimeBridgeHash { get; init; } = "";
    public string LockPath { get; init; } = "";
    public string GeneratedOutputRoot { get; init; } = "";
    public IReadOnlyList<SagaProjectKit.Core.ProjectDiagnostic> Diagnostics { get; init; } = [];
}

internal sealed record VerifiedPackageGraph
{
    public ProjectLoadResult Project { get; init; } = new();
    public string DistributionRoot { get; init; } = "";
    public IReadOnlyList<LocalDataPackage> LocalData { get; init; } = [];
    public IReadOnlyList<LocalCodePackage> LocalCode { get; init; } = [];
    public SagaPackageLock Lock { get; init; } = new();
    public VerifiedRuntimeBridge RuntimeBridge { get; init; } = new();
    public IReadOnlyList<SagaProjectKit.Core.ProjectDiagnostic> Diagnostics { get; init; } = [];
    public bool Passed => Project.Passed && Diagnostics.All(item => item.Severity != "Error");
}

internal sealed record VerifiedRuntimeBridge
{
    public string SourcePath { get; init; } = "";
    public byte[] Bytes { get; init; } = [];
    public string Hash { get; init; } = "";
}

internal sealed class PackageResolutionException(string code, string path, string message)
    : InvalidOperationException(message)
{
    public string Code { get; } = code;
    public string DiagnosticPath { get; } = path;
}

internal sealed record GenerationCurrent
{
    public int SchemaVersion { get; init; }
    public string GenerationId { get; init; } = "";
    public string GenerationHash { get; init; } = "";
    public string GraphHash { get; init; } = "";
    public string ProjectId { get; init; } = "";
    public string ProjectHash { get; init; } = "";
    public string GenerationManifestPath { get; init; } = "";
    public string GenerationManifestHash { get; init; } = "";
}

internal sealed record GenerationFile
{
    public string Path { get; init; } = "";
    public string Hash { get; init; } = "";
}

internal sealed record GenerationManifest
{
    public int SchemaVersion { get; init; }
    public string GenerationId { get; init; } = "";
    public string GenerationHash { get; init; } = "";
    public string GraphHash { get; init; } = "";
    public string ProjectId { get; init; } = "";
    public string ProjectHash { get; init; } = "";
    public IReadOnlyList<GenerationFile> Files { get; init; } = [];
}

internal static class PackageResolutionService
{
    private const string EngineVersion = PackageCompatibility.RuntimeVersion;
    private static readonly JsonSerializerOptions Options = CanonicalJson.SerializerOptions;

    public static PackageResolutionReport Resolve(string projectInput, string engineRoot,
        string lockPath, string generatedOutputRoot, string runtimeBridgePath)
    {
        var graph = BuildGraph(projectInput, engineRoot, runtimeBridgePath);
        if (!graph.Passed)
        {
            return Report("resolve", graph, lockPath, generatedOutputRoot, graph.Diagnostics);
        }
        try
        {
            PackageGenerationPublisher.Publish(graph, lockPath, generatedOutputRoot,
                runtimeBridgePath, publishLock: true);
            return Report("resolve", graph, lockPath, generatedOutputRoot, []);
        }
        catch (PackageResolutionException exception)
        {
            return Report("resolve", graph, lockPath, generatedOutputRoot,
                [Error(exception.Code, exception.DiagnosticPath, exception.Message)]);
        }
        catch (Exception exception)
        {
            return Report("resolve", graph, lockPath, generatedOutputRoot,
                [Error("Package.Resolve.PublishFailed", lockPath, exception.Message)]);
        }
    }

    public static PackageResolutionReport ResolveCandidate(string projectInput,
        string projectRoot, string engineRoot, string lockPath,
        string generatedOutputRoot, string runtimeBridgePath)
    {
        var graph = BuildGraph(projectInput, engineRoot, runtimeBridgePath, projectRoot);
        if (!graph.Passed)
            return Report("resolve-candidate", graph, lockPath,
                generatedOutputRoot, graph.Diagnostics);
        try
        {
            PackageGenerationPublisher.Publish(graph, lockPath, generatedOutputRoot,
                runtimeBridgePath, publishLock: true);
            return Report("resolve-candidate", graph, lockPath,
                generatedOutputRoot, []);
        }
        catch (PackageResolutionException exception)
        {
            return Report("resolve-candidate", graph, lockPath,
                generatedOutputRoot,
                [Error(exception.Code, exception.DiagnosticPath, exception.Message)]);
        }
        catch (Exception exception)
        {
            return Report("resolve-candidate", graph, lockPath,
                generatedOutputRoot,
                [Error("Package.ResolveCandidate.PublishFailed", lockPath,
                    exception.Message)]);
        }
    }

    public static PackageResolutionReport RefreshGeneration(string projectInput,
        string engineRoot, string lockPath, string generatedOutputRoot,
        string runtimeBridgePath)
    {
        var verified = Verify(projectInput, engineRoot, lockPath,
            runtimeBridgePath);
        if (verified.Status != "Passed")
            return verified with { Command = "generation-refresh" };
        var graph = BuildGraph(projectInput, engineRoot, runtimeBridgePath);
        if (!graph.Passed || graph.Lock.GraphHash != verified.GraphHash ||
            graph.Lock.ProjectHash != verified.ProjectHash ||
            graph.RuntimeBridge.Hash != verified.RuntimeBridgeHash)
            return Report("generation-refresh", graph, lockPath, generatedOutputRoot,
                [.. graph.Diagnostics, Error("Package.Generation.InputsChanged", projectInput,
                    "The project or its packages changed after verification.")]);
        try
        {
            PackageGenerationPublisher.Publish(graph, lockPath, generatedOutputRoot,
                runtimeBridgePath, publishLock: false);
            return Report("generation-refresh", graph, lockPath,
                generatedOutputRoot, []);
        }
        catch (PackageResolutionException exception)
        {
            return Report("generation-refresh", graph, lockPath,
                generatedOutputRoot,
                [Error(exception.Code, exception.DiagnosticPath, exception.Message)]);
        }
        catch (Exception exception)
        {
            return Report("generation-refresh", graph, lockPath,
                generatedOutputRoot,
                [Error("Package.Generation.RefreshFailed", generatedOutputRoot,
                    exception.Message)]);
        }
    }

    public static PackageResolutionReport Verify(string projectInput, string engineRoot, string lockPath,
        string runtimeBridgePath, string generatedOutputRoot = "",
        string projectRoot = "")
    {
        var graph = BuildGraph(projectInput, engineRoot, runtimeBridgePath,
            projectRoot);
        var diagnostics = graph.Diagnostics.ToList();
        SagaPackageLock? existing = null;
        if (!File.Exists(lockPath))
        {
            diagnostics.Add(Error("Package.Lock.Missing", lockPath, "SagaPackage.lock is missing."));
        }
        else
        {
            try
            {
                existing = ReadLock(lockPath, graph, diagnostics);
            }
            catch (Exception exception) when (exception is JsonException or IOException or
                InvalidOperationException or UnauthorizedAccessException or FormatException or ArgumentException)
            {
                diagnostics.Add(Error("Package.Lock.ParseFailed", lockPath, exception.Message));
            }
        }
        if (existing is not null)
        {
            if (existing.ProjectId != graph.Lock.ProjectId || existing.IntentHash != graph.Lock.IntentHash)
            {
                diagnostics.Add(Error("Package.Lock.StaleIntent", lockPath,
                    "Lock project identity, project hash, or dependency intent is stale."));
            }
            else if (existing.ProjectHash != graph.Lock.ProjectHash)
            {
                // The project file changed (a scene or input map was added, say)
                // while its dependencies stayed the same.
                diagnostics.Add(Error("Package.Lock.ProjectChanged", lockPath,
                    "The project file changed since the lock was written; its dependencies did not."));
            }
            // Automatic engine relocking must never approve edited project data.
            foreach (var entry in graph.LocalData.Select(item => item.Package)
                         .Concat(graph.LocalCode.Select(item => item.Package)))
            {
                if (!existing.Packages.Any(item => item.PackageId == entry.PackageId &&
                    item.Version == entry.Version && item.Trust == entry.Trust &&
                    item.SourceIdentity == entry.SourceIdentity && item.SourceHash == entry.SourceHash))
                    diagnostics.Add(Error("Package.Lock.LocalSourceChanged", entry.PackageId,
                        "Local package contents changed. Review and resolve the project explicitly."));
            }
            var existingArtifacts = new Dictionary<string, LockedArtifact>(StringComparer.Ordinal);
            foreach (var artifact in existing.Packages.SelectMany(package => package.Artifacts))
            {
                if (!existingArtifacts.TryAdd(artifact.ArtifactId, artifact))
                {
                    diagnostics.Add(Error("Package.Lock.DuplicateArtifact", artifact.ArtifactId,
                        "Locked artifact identities must be unique."));
                }
            }
            foreach (var expected in graph.Lock.Packages.SelectMany(package => package.Artifacts))
            {
                if (!existingArtifacts.TryGetValue(expected.ArtifactId, out var actual) ||
                    actual.ArtifactHash != expected.ArtifactHash || actual.DistributionPath != expected.DistributionPath)
                {
                    diagnostics.Add(Error("Package.Lock.ArtifactHashMismatch", expected.ArtifactId,
                        "Locked artifact path or hash does not match the trusted engine distribution."));
                }
            }
            if (existing.GraphHash != graph.Lock.GraphHash ||
                CanonicalJson.Hash(CanonicalJson.Serialize(existing.Packages)) !=
                CanonicalJson.Hash(CanonicalJson.Serialize(graph.Lock.Packages)))
            {
                diagnostics.Add(Error("Package.Lock.GraphMismatch", lockPath,
                    "Locked package graph does not match the verified dependency graph."));
            }
        }
        if (!string.IsNullOrWhiteSpace(generatedOutputRoot) && graph.Passed)
            ValidateSelectedGeneration(generatedOutputRoot, lockPath, existing, graph, diagnostics);
        return Report("lock-verify", graph, lockPath, generatedOutputRoot, Sort(diagnostics));
    }

    private static string DependencyHash(string intentHash, object packages) =>
        CanonicalJson.Hash(CanonicalJson.Serialize(new { engineVersion = EngineVersion, intentHash, packages }));

    // Migration is a reviewed change of the lock file. Verification and
    // generation-refresh never write it. Project local data must still match.
    private static SagaPackageLock? ReadLock(string path, VerifiedPackageGraph graph,
        List<ProjectDiagnostic> diagnostics)
    {
        var bytes = File.ReadAllBytes(path);
        var root = JsonNode.Parse(bytes)?.AsObject() ?? throw new JsonException("Empty package lock.");
        var schema = root["schemaVersion"]?.GetValue<int>();
        if (schema is not (1 or PackageCompatibility.LockSchemaVersion) ||
            root["engineVersion"]?.GetValue<string>() != EngineVersion)
        {
            diagnostics.Add(Error("Package.Lock.SchemaOrEngineMismatch", path,
                $"Unsupported lock schema or package contract. Expected v{PackageCompatibility.LockSchemaVersion} for {EngineVersion}."));
            return null;
        }

        var packages = root["packages"]?.AsArray() ?? throw new JsonException("Missing packages.");
        var intent = root["intentHash"]?.GetValue<string>() ?? throw new JsonException("Missing intent.");
        var storedHash = root["graphHash"]?.GetValue<string>();
        if (storedHash != DependencyHash(intent, packages))
        {
            diagnostics.Add(Error("Package.Lock.InvalidGraphHash", path,
                "The stored graph hash does not match the lock's own package records."));
            if (schema == 1) return null;
        }

        if (schema == 1)
        {
            // Verify the old graph above before projecting it into v2. Only
            // the per-build assembly hashes are retired from package records.
            foreach (var package in packages)
            {
                var artifacts = package?["artifacts"]?.AsArray() ?? throw new JsonException("Missing artifacts.");
                foreach (var item in artifacts)
                {
                    var artifact = item?.AsObject() ?? throw new JsonException("Missing artifact.");
                    var pin = artifact["resolvedAssemblyHash"]?.GetValue<string>();
                    if (artifact["kind"]?.GetValue<string>() == "managedReference"
                        ? pin is null || !IsHash(pin) : pin != "")
                        throw new JsonException("Invalid v1 assembly pin.");
                    artifact.Remove("resolvedAssemblyHash");
                }
            }
            root["schemaVersion"] = PackageCompatibility.LockSchemaVersion;
            root["graphHash"] = DependencyHash(intent, packages);
            diagnostics.Add(Error("Package.Lock.UpgradeRequired", path,
                $"Lock v1 needs v2. Graph {storedHash} -> {graph.Lock.GraphHash}. " +
                "Review the candidate with resolve-candidate, then resolve to upgrade. " +
                "RuntimeBridge bytes are pinned by the generated C# references."));
        }

        var result = root.Deserialize<SagaPackageLock>(Options) ?? throw new JsonException("Empty lock.");
        if (!JsonNode.DeepEquals(root, JsonSerializer.SerializeToNode(result, Options)) ||
            result.Packages.Any(p => p is null || p.Artifacts is null ||
                p.Artifacts.Any(a => a is null || string.IsNullOrWhiteSpace(a.ArtifactId))))
            throw new JsonException("The package lock has unknown, missing or invalid fields.");
        return result;
    }

    public static VerifiedPackageGraph BuildGraph(string projectInput, string engineRoot,
        string runtimeBridgePath = "", string projectRoot = "")
    {
        var project = new ProjectLoader().Load(projectInput, checkReferences: true,
            referenceRoot: projectRoot);
        var diagnostics = project.Diagnostics.ToList();
        var runtimeBridge = ReadRuntimeBridge(runtimeBridgePath, diagnostics);
        var distributionRoot = Path.GetFullPath(Path.Combine(ResolveEngineRoot(engineRoot), "Engine", "Distribution"));
        var packages = new List<LockedPackage>();
        var localData = new List<LocalDataPackage>();
        var localCode = new List<LocalCodePackage>();
        var visited = new HashSet<string>(StringComparer.Ordinal);
        var builtins = new List<ProjectDependency>();
        if (project.Manifest is not null)
        {
            foreach (var intent in project.Manifest.Dependencies.OrderBy(item => item.PackageId, StringComparer.Ordinal))
            {
                // ProjectLoader already diagnosed the missing field. Do not
                // pass a null identity to the package lookup or path builder.
                if (string.IsNullOrWhiteSpace(intent.PackageId)) continue;
                if (!visited.Add(intent.PackageId))
                {
                    diagnostics.Add(Error("Package.Resolve.DuplicatePackage", intent.PackageId,
                        "Declare each package once and list all required modules together."));
                    continue;
                }
                if (intent.Source is null)
                {
                    builtins.Add(intent);
                    continue;
                }
                try
                {
                    if (LocalDataPackage.IsCode(project.ProjectRoot, intent.PackageId))
                    {
                        var code = LocalCodePackage.Load(project.ProjectRoot, intent);
                        localCode.Add(code);
                        packages.Add(code.Package);
                    }
                    else
                    {
                        var library = LocalDataPackage.Load(project.ProjectRoot, intent);
                        localData.Add(library);
                        packages.Add(library.Package);
                    }
                }
                catch (PackageCodeException exception)
                {
                    diagnostics.Add(Error(exception.Code, intent.PackageId, exception.Message));
                }
                catch (Exception exception) when (exception is IOException or InvalidDataException or
                    JsonException or UnauthorizedAccessException or InvalidOperationException)
                {
                    diagnostics.Add(Error("Package.Local.Invalid", intent.PackageId,
                        exception.Message));
                }
            }
        }
        foreach (var (intent, requiredBy) in WithBuiltinDependencies(builtins, distributionRoot,
                     localData.Select(item => item.Package.PackageId)
                         .Concat(localCode.Select(item => item.Package.PackageId)), diagnostics))
            ResolveDependency(intent, distributionRoot, runtimeBridge, packages, diagnostics, requiredBy);
        var orderedPackages = packages.OrderBy(item => item.PackageId, StringComparer.Ordinal)
            .ThenBy(item => item.Version, StringComparer.Ordinal).ToArray();
        foreach (var duplicate in orderedPackages.SelectMany(item => item.Artifacts)
                     .GroupBy(item => item.ArtifactId, StringComparer.Ordinal).Where(item => item.Count() > 1))
            diagnostics.Add(Error("Package.Resolve.DuplicateArtifact", duplicate.Key,
                "Package artifact identities must be unique across the complete resolved graph."));
        ValidateRuntimeBackedOwnership(orderedPackages, distributionRoot, diagnostics);
        // Package code builds on Saga's always-on game basics.
        if (localCode.Count != 0 && !orderedPackages.Any(item =>
                item.PackageId == "com.saga.gameplay.foundation"))
            diagnostics.Add(Error("Package.Code.FoundationRequired", localCode[0].Package.PackageId,
                "Code packages need Game basics (com.saga.gameplay.foundation) in the project."));
        // Two code packages must never claim the same C# names, or a script
        // could not tell whose module it is using.
        var namespaces = localCode.SelectMany(package => package.Modules.Select(module =>
            (package.Package.PackageId, module.Namespace))).ToArray();
        foreach (var (packageId, ns) in namespaces)
            if (namespaces.Any(other => other.PackageId != packageId &&
                    (other.Namespace == ns ||
                     other.Namespace.StartsWith(ns + ".", StringComparison.Ordinal))))
                diagnostics.Add(Error("Package.Code.NamespaceConflict", packageId,
                    $"Namespace {ns} is also used by another code package in this project."));
        var intentPayload = project.Manifest?.Dependencies
            .OrderBy(item => item.PackageId, StringComparer.Ordinal)
            .Select(item => item with
            {
                Modules = item.Modules.OrderBy(module => module, StringComparer.Ordinal).ToArray(),
                Permissions = item.Permissions?.Order(StringComparer.Ordinal).ToArray(),
            }).ToArray() ?? [];
        var intentHash = CanonicalJson.Hash(CanonicalJson.Serialize(intentPayload));
        var graphHash = DependencyHash(intentHash, orderedPackages);
        return new VerifiedPackageGraph
        {
            Project = project,
            DistributionRoot = Normalize(distributionRoot),
            LocalData = localData,
            LocalCode = localCode,
            Lock = new SagaPackageLock
            {
                ProjectId = project.Manifest?.ProjectId ?? "",
                ProjectHash = project.ProjectHash,
                IntentHash = intentHash,
                GraphHash = graphHash,
                Packages = orderedPackages,
            },
            RuntimeBridge = runtimeBridge,
            Diagnostics = Sort(diagnostics),
        };
    }

    private static VerifiedRuntimeBridge ReadRuntimeBridge(string runtimeBridgePath,
        List<SagaProjectKit.Core.ProjectDiagnostic> diagnostics)
    {
        if (string.IsNullOrWhiteSpace(runtimeBridgePath)) return new();
        try
        {
            var fullPath = Path.GetFullPath(runtimeBridgePath);
            var bytes = File.ReadAllBytes(fullPath);
            // Inspect metadata without loading or executing the supplied assembly.
            using var stream = new MemoryStream(bytes, writable: false);
            using var image = new PEReader(stream);
            if (!image.HasMetadata)
                throw new BadImageFormatException("RuntimeBridge has no managed metadata.");
            var metadata = image.GetMetadataReader();
            var assembly = metadata.GetAssemblyDefinition();
            if (metadata.GetString(assembly.Name) != "SagaScript.RuntimeBridge" ||
                assembly.Version != new Version(EngineVersion + ".0"))
            {
                diagnostics.Add(Error("Package.Resolve.RuntimeBridgeIncompatible", runtimeBridgePath,
                    $"Expected SagaScript.RuntimeBridge for package contract {EngineVersion}."));
                return new();
            }
            return new VerifiedRuntimeBridge
            {
                SourcePath = fullPath,
                Bytes = bytes,
                Hash = CanonicalJson.Hash(bytes),
            };
        }
        catch (Exception exception) when (exception is IOException or UnauthorizedAccessException or
            BadImageFormatException or InvalidOperationException or ArgumentException)
        {
            diagnostics.Add(Error("Package.Resolve.RuntimeBridgeInvalid", runtimeBridgePath, exception.Message));
            return new();
        }
    }

    private static void ValidateSelectedGeneration(string generatedOutputRoot, string trackedLockPath,
        SagaPackageLock? trackedLock, VerifiedPackageGraph graph,
        List<SagaProjectKit.Core.ProjectDiagnostic> diagnostics)
    {
        var root = Path.GetFullPath(generatedOutputRoot);
        var currentPath = Path.Combine(root, "manifests", "current.json");
        if (!File.Exists(currentPath))
        {
            diagnostics.Add(Error("Package.Generation.CurrentMissing", currentPath,
                "Selected package generation current.json is missing."));
            return;
        }

        GenerationCurrent? current;
        try
        {
            current = JsonSerializer.Deserialize<GenerationCurrent>(File.ReadAllBytes(currentPath), Options);
        }
        catch (JsonException exception)
        {
            diagnostics.Add(Error("Package.Generation.CurrentInvalid", currentPath, exception.Message));
            return;
        }
        if (current is null || current.SchemaVersion != 1 ||
            !IsHash(current.GenerationHash) || !IsHash(current.GraphHash) ||
            !IsHash(current.ProjectHash) || !IsHash(current.GenerationManifestHash))
        {
            diagnostics.Add(Error("Package.Generation.CurrentInvalid", currentPath,
                "current.json requires schemaVersion 1 and lowercase SHA-256 hash fields."));
            return;
        }
        if (current.GenerationId != current.GenerationHash["sha256:".Length..])
            diagnostics.Add(Error("Package.Generation.IdentityMismatch", currentPath,
                "generationId must equal the selected generationHash payload."));
        if (current.GraphHash != graph.Lock.GraphHash || current.ProjectId != graph.Lock.ProjectId ||
            current.ProjectHash != graph.Lock.ProjectHash)
            diagnostics.Add(Error("Package.Generation.IdentityMismatch", currentPath,
                "Selected generation graph or project identity does not match the verified project."));

        var expectedManifestPath = $"generations/{GenerationPaths.DirectoryName(current.GenerationId)}/generation.json";
        if (Normalize(current.GenerationManifestPath) != expectedManifestPath ||
            !TryResolveContained(root, current.GenerationManifestPath, out var manifestPath))
        {
            diagnostics.Add(Error("Package.Generation.PathUnsafe", current.GenerationManifestPath,
                "Selected generation manifest path must stay inside its immutable generation."));
            return;
        }
        if (!File.Exists(manifestPath))
        {
            diagnostics.Add(Error("Package.Generation.ManifestMissing", manifestPath,
                "Selected immutable generation manifest is missing."));
            return;
        }
        var manifestBytes = File.ReadAllBytes(manifestPath);
        if (CanonicalJson.Hash(manifestBytes) != current.GenerationManifestHash)
            diagnostics.Add(Error("Package.Generation.ManifestHashMismatch", manifestPath,
                "Selected generation manifest bytes do not match current.json."));

        GenerationManifest? manifest;
        try
        {
            manifest = JsonSerializer.Deserialize<GenerationManifest>(manifestBytes, Options);
        }
        catch (JsonException exception)
        {
            diagnostics.Add(Error("Package.Generation.ManifestInvalid", manifestPath, exception.Message));
            return;
        }
        if (manifest is null || manifest.SchemaVersion != 1 ||
            manifest.GenerationId != current.GenerationId || manifest.GenerationHash != current.GenerationHash ||
            manifest.GraphHash != current.GraphHash || manifest.ProjectId != current.ProjectId ||
            manifest.ProjectHash != current.ProjectHash)
        {
            diagnostics.Add(Error("Package.Generation.IdentityMismatch", manifestPath,
                "Generation manifest identity must match current.json."));
            return;
        }
        var orderedEntries = manifest.Files.OrderBy(item => item.Path, StringComparer.Ordinal).ToArray();
        var computedGenerationHash = CanonicalJson.Hash(CanonicalJson.Serialize(new
        {
            graphHash = manifest.GraphHash,
            files = orderedEntries.Select(item => new { path = item.Path, hash = item.Hash }).ToArray(),
        }));
        if (computedGenerationHash != manifest.GenerationHash ||
            manifest.GenerationId != computedGenerationHash["sha256:".Length..])
            diagnostics.Add(Error("Package.Generation.IdentityMismatch", manifestPath,
                "Generation ID/hash does not match its graph and file set."));

        var generationRoot = Path.GetDirectoryName(manifestPath)!;
        var entries = new Dictionary<string, GenerationFile>(StringComparer.Ordinal);
        foreach (var entry in orderedEntries)
        {
            if (!entries.TryAdd(entry.Path, entry))
            {
                diagnostics.Add(Error("Package.Generation.DuplicateFile", entry.Path,
                    "Generation file paths must be unique."));
                continue;
            }
            if (!IsHash(entry.Hash) || !TryResolveContained(generationRoot, entry.Path, out var filePath))
            {
                diagnostics.Add(Error("Package.Generation.FileInvalid", entry.Path,
                    "Generation file path or hash is invalid."));
                continue;
            }
            if (!File.Exists(filePath) || CanonicalJson.HashFile(filePath) != entry.Hash)
                diagnostics.Add(Error("Package.Generation.FileHashMismatch", entry.Path,
                    "Generation file bytes do not match the immutable manifest."));
        }

        foreach (var required in new[]
                 {
                     "SagaPackage.lock", "csharp_references_v1.json", "api_surfaces_v1.json",
                     "visual_blocks_surfaces_v1.json",
                 })
            if (!entries.ContainsKey(required))
                diagnostics.Add(Error("Package.Generation.FileMissing", required,
                    "Selected package generation is incomplete."));

        var hasLocalFile = entries.TryGetValue(LocalDataPackage.Output, out var localFile);
        if (graph.LocalData.Count == 0 ? hasLocalFile :
            localFile?.Hash != CanonicalJson.Hash(LocalDataPackage.Serialize(graph)))
            diagnostics.Add(Error("Package.Generation.LocalDataMismatch", LocalDataPackage.Output,
                "The selected data modules do not match the verified package graph."));
        var hasCodeFile = entries.TryGetValue(LocalCodePackage.Output, out var codeFile);
        if (graph.LocalCode.Count == 0 ? hasCodeFile :
            codeFile?.Hash != CanonicalJson.Hash(LocalCodePackage.Serialize(graph)))
            diagnostics.Add(Error("Package.Generation.PackageCodeMismatch", LocalCodePackage.Output,
                "The package code in this generation does not match the verified package graph."));
        foreach (var (path, bytes) in LocalCodePackage.GenerationFiles(graph))
            if (!entries.TryGetValue(path, out var copy) || copy.Hash != CanonicalJson.Hash(bytes))
                diagnostics.Add(Error("Package.Generation.PackageCodeMismatch", path,
                    "A package source copy is missing or differs from the verified package graph."));

        if (trackedLock is null || !entries.ContainsKey("SagaPackage.lock")) return;
        var generationLockPath = Path.Combine(generationRoot, "SagaPackage.lock");
        if (!File.Exists(generationLockPath)) return;
        var trackedBytes = File.ReadAllBytes(trackedLockPath);
        var generationLockBytes = File.ReadAllBytes(generationLockPath);
        if (!trackedBytes.AsSpan().SequenceEqual(generationLockBytes))
            diagnostics.Add(Error("Package.Generation.TrackedLockMismatch", generationLockPath,
                "Tracked lock differs from the selected generation."));

        // The trusted toolchain supplies the binary. Check both its immutable
        // copy and the exact reference metadata used by the script compiler.
        var bridge = graph.Lock.Packages.SelectMany(package => package.Artifacts)
            .SingleOrDefault(item => item.Kind == "managedReference");
        if (bridge is not null &&
            (!entries.TryGetValue(bridge.ResolvedAssemblyLogicalPath, out var binary) ||
             binary.Hash != graph.RuntimeBridge.Hash))
            diagnostics.Add(Error("Package.Generation.RuntimeBridgeMismatch", manifestPath,
                "The selected generation uses a different RuntimeBridge. Refresh the generation."));
        if (!entries.TryGetValue("csharp_references_v1.json", out var reference) ||
            reference.Hash != CanonicalJson.Hash(PackageGenerationPublisher.ReferenceManifest(graph)))
            diagnostics.Add(Error("Package.Generation.RuntimeBridgeMismatch", manifestPath,
                "The C# reference manifest does not describe this engine's RuntimeBridge."));
    }

    private static bool TryResolveContained(string root, string relative, out string fullPath)
    {
        fullPath = "";
        if (!ProjectLoader.IsProjectRelative(Normalize(relative))) return false;
        var fullRoot = Path.GetFullPath(root);
        fullPath = Path.GetFullPath(Path.Combine(fullRoot, relative));
        var prefix = fullRoot.TrimEnd(Path.DirectorySeparatorChar) + Path.DirectorySeparatorChar;
        return fullPath.StartsWith(prefix, StringComparison.Ordinal);
    }

    private static bool IsHash(string value) => Regex.IsMatch(value, "^sha256:[0-9a-f]{64}$");

    // Adds the built-in packages the requested ones build on, the way a
    // Debian package brings its Depends. A required package gets at least
    // the modules its dependents list, and remembers who required it.
    // Dependency intent stays what the project wrote; the lock shows the rest.
    private static List<(ProjectDependency Intent, IReadOnlyList<string>? RequiredBy)>
        WithBuiltinDependencies(IReadOnlyList<ProjectDependency> requested, string distributionRoot,
            IEnumerable<string> localPackageIds, List<ProjectDiagnostic> diagnostics)
    {
        var local = localPackageIds.ToHashSet(StringComparer.Ordinal);
        var modules = new SortedDictionary<string, SortedSet<string>>(StringComparer.Ordinal);
        var requiredBy = new Dictionary<string, SortedSet<string>>(StringComparer.Ordinal);
        var intents = new Dictionary<string, ProjectDependency>(StringComparer.Ordinal);
        var edges = new Dictionary<string, IReadOnlyList<BuiltinDependency>>(StringComparer.Ordinal);
        var pending = new Queue<string>();
        foreach (var intent in requested)
        {
            intents[intent.PackageId] = intent;
            modules[intent.PackageId] = new SortedSet<string>(intent.Modules, StringComparer.Ordinal);
            pending.Enqueue(intent.PackageId);
        }
        while (pending.Count != 0)
        {
            var packageId = pending.Dequeue();
            if (edges.ContainsKey(packageId)) continue;
            var dependencies = ReadBuiltinDependencies(distributionRoot, packageId, diagnostics);
            edges[packageId] = dependencies;
            foreach (var dependency in dependencies)
            {
                if (local.Contains(dependency.PackageId))
                {
                    diagnostics.Add(Error("Package.Resolve.DependencyShadowed", dependency.PackageId,
                        $"{packageId} needs the built-in {dependency.PackageId}, but a project package has that id."));
                    continue;
                }
                if (!modules.TryGetValue(dependency.PackageId, out var selected))
                    modules[dependency.PackageId] = selected = new SortedSet<string>(StringComparer.Ordinal);
                selected.UnionWith(dependency.Modules);
                if (!requiredBy.TryGetValue(dependency.PackageId, out var owners))
                    requiredBy[dependency.PackageId] = owners = new SortedSet<string>(StringComparer.Ordinal);
                owners.Add(packageId);
                pending.Enqueue(dependency.PackageId);
            }
        }
        // A package may not build on itself through others: nothing could be
        // removed first, and neither could be understood alone.
        var state = new Dictionary<string, int>(StringComparer.Ordinal);
        foreach (var packageId in edges.Keys.Order(StringComparer.Ordinal))
            if (FindCycle(packageId, edges, state) is { } cycle)
            {
                diagnostics.Add(Error("Package.Resolve.DependencyCycle", cycle,
                    $"Built-in packages depend on each other in a circle: {cycle}."));
                break;
            }
        var result = new List<(ProjectDependency Intent, IReadOnlyList<string>? RequiredBy)>();
        foreach (var (packageId, selected) in modules)
        {
            var intent = intents.TryGetValue(packageId, out var declared)
                ? declared with { Modules = selected.ToArray() }
                : new ProjectDependency { PackageId = packageId, Version = EngineVersion, Modules = selected.ToArray() };
            result.Add((intent, requiredBy.TryGetValue(packageId, out var owners) ? owners.ToArray() : null));
        }
        return result;
    }

    // Depth first: a package seen again while still on the path closes a circle.
    private static string? FindCycle(string packageId,
        IReadOnlyDictionary<string, IReadOnlyList<BuiltinDependency>> edges, Dictionary<string, int> state,
        List<string>? path = null)
    {
        path ??= [];
        if (state.TryGetValue(packageId, out var seen))
            return seen == 1
                ? string.Join(" -> ", path.Skip(path.IndexOf(packageId)).Append(packageId))
                : null;
        state[packageId] = 1;
        path.Add(packageId);
        var dependencies = edges.TryGetValue(packageId, out var list) ? list : Array.Empty<BuiltinDependency>();
        foreach (var dependency in dependencies)
            if (FindCycle(dependency.PackageId, edges, state, path) is { } cycle)
                return cycle;
        path.RemoveAt(path.Count - 1);
        state[packageId] = 2;
        return null;
    }

    // Reads only what a package builds on. ResolveDependency checks the rest
    // of the manifest, and reports a package that is missing.
    private static IReadOnlyList<BuiltinDependency> ReadBuiltinDependencies(string distributionRoot,
        string packageId, List<ProjectDiagnostic> diagnostics)
    {
        if (!Regex.IsMatch(packageId, "^[a-z0-9]+(?:[.-][a-z0-9]+)*$")) return [];
        var manifestPath = Path.Combine(distributionRoot, "Packages", packageId, EngineVersion, "package.json");
        if (!File.Exists(manifestPath)) return [];
        try
        {
            using var document = JsonDocument.Parse(File.ReadAllBytes(manifestPath));
            if (!document.RootElement.TryGetProperty("dependencies", out var value)) return [];
            var dependencies = value.Deserialize<BuiltinDependency[]>(Options) ?? [];
            var valid = new List<BuiltinDependency>();
            foreach (var dependency in dependencies)
            {
                if (dependency is null || dependency.PackageId == packageId ||
                    !Regex.IsMatch(dependency.PackageId, "^[a-z0-9]+(?:[.-][a-z0-9]+)*$") ||
                    dependency.Modules is null || dependency.Modules.Count == 0 ||
                    dependency.Modules.Any(string.IsNullOrWhiteSpace) ||
                    dependency.Modules.Distinct(StringComparer.Ordinal).Count() != dependency.Modules.Count ||
                    valid.Any(item => item.PackageId == dependency.PackageId))
                {
                    diagnostics.Add(Error("Package.Resolve.DependencyInvalid", manifestPath,
                        "Each dependency names another built-in package once, with at least one module."));
                    continue;
                }
                valid.Add(dependency);
            }
            return valid;
        }
        catch (JsonException exception)
        {
            diagnostics.Add(Error("Package.Resolve.DependencyInvalid", manifestPath, exception.Message));
            return [];
        }
    }

    private static void ResolveDependency(ProjectDependency intent, string distributionRoot,
        VerifiedRuntimeBridge runtimeBridge,
        List<LockedPackage> packages, List<SagaProjectKit.Core.ProjectDiagnostic> diagnostics,
        IReadOnlyList<string>? requiredBy = null)
    {
        if (!Regex.IsMatch(intent.PackageId, "^[a-z0-9]+(?:[.-][a-z0-9]+)*$"))
        {
            diagnostics.Add(Error("Package.Resolve.PackageIdInvalid", intent.PackageId,
                "Package id is not a safe built-in identity."));
            return;
        }
        if (intent.Version != EngineVersion)
        {
            diagnostics.Add(Error("Package.Resolve.VersionMismatch", intent.PackageId,
                $"Built-in packages require contract version {EngineVersion}."));
            return;
        }
        var manifestPath = Path.Combine(distributionRoot, "Packages", intent.PackageId, intent.Version, "package.json");
        if (!File.Exists(manifestPath))
        {
            diagnostics.Add(Error("Package.Resolve.BuiltinNotFound", intent.PackageId,
                "Requested built-in package is not present in the engine distribution."));
            return;
        }
        BuiltinPackageManifest? manifest;
        try
        {
            using var document = JsonDocument.Parse(File.ReadAllBytes(manifestPath));
            RejectUnknown(document.RootElement, manifestPath,
                ["schemaVersion", "packageId", "version", "trust", "license", "origin", "modules", "artifacts",
                 "dependencies"], diagnostics);
            manifest = document.RootElement.Deserialize<BuiltinPackageManifest>(Options);
        }
        catch (JsonException exception)
        {
            diagnostics.Add(Error("Package.Resolve.ManifestParseFailed", manifestPath, exception.Message));
            return;
        }
        if (manifest is null || manifest.SchemaVersion != 1 || manifest.PackageId != intent.PackageId ||
            manifest.Version != intent.Version)
        {
            diagnostics.Add(Error("Package.Resolve.ManifestIdentityMismatch", manifestPath,
                "Built-in package manifest schema or identity does not match intent."));
            return;
        }
        if (manifest.Trust != "TrustedEngineDistribution")
        {
            diagnostics.Add(Error("Package.Resolve.TrustRejected", manifestPath,
                "Built-in executable artifacts require TrustedEngineDistribution."));
        }
        if (string.IsNullOrWhiteSpace(manifest.License) || string.IsNullOrWhiteSpace(manifest.Origin))
        {
            diagnostics.Add(Error("Package.Resolve.ProvenanceGap", manifestPath,
                "Built-in package needs license and origin provenance."));
        }
        if (manifest.Modules.Distinct(StringComparer.Ordinal).Count() != manifest.Modules.Count)
        {
            diagnostics.Add(Error("Package.Resolve.DuplicateModule", manifestPath,
                "Built-in package module identities must be unique."));
        }
        foreach (var module in intent.Modules.Where(module => !manifest.Modules.Contains(module, StringComparer.Ordinal)))
        {
            diagnostics.Add(Error("Package.Resolve.ModuleUnsupported", module,
                "Requested module is not supplied by the built-in package."));
        }
        var artifacts = new List<LockedArtifact>();
        foreach (var artifact in manifest.Artifacts.OrderBy(item => item.ArtifactId, StringComparer.Ordinal))
        {
            if (!string.IsNullOrWhiteSpace(artifact.Module) &&
                !intent.Modules.Contains(artifact.Module, StringComparer.Ordinal))
            {
                continue;
            }
            if (string.IsNullOrWhiteSpace(artifact.ArtifactId) ||
                artifacts.Any(item => item.ArtifactId == artifact.ArtifactId))
            {
                diagnostics.Add(Error("Package.Resolve.ArtifactIdentityInvalid", artifact.ArtifactId,
                    "Built-in package artifact identities must be non-empty and unique."));
                continue;
            }
            if (artifact.Kind is not ("managedReference" or "analyzer" or "apiSurface"))
            {
                diagnostics.Add(Error("Package.Resolve.ArtifactKindUnsupported", artifact.ArtifactId,
                    "Built-in package artifact kind is unsupported."));
                continue;
            }
            if (!ProjectLoader.IsProjectRelative(artifact.Path))
            {
                diagnostics.Add(Error("Package.Resolve.ArtifactPathUnsafe", artifact.Path,
                    "Artifact path must be distribution-relative."));
                continue;
            }
            var fullPath = Path.GetFullPath(Path.Combine(distributionRoot, artifact.Path));
            var prefix = distributionRoot.TrimEnd(Path.DirectorySeparatorChar) + Path.DirectorySeparatorChar;
            if (!fullPath.StartsWith(prefix, StringComparison.Ordinal) ||
                (artifact.Kind is "managedReference" or "analyzer" && manifest.Trust != "TrustedEngineDistribution"))
            {
                diagnostics.Add(Error("Package.Resolve.ExecutableTrustRejected", artifact.ArtifactId,
                    "Executable reference/analyzer resolution is restricted to the trusted engine distribution."));
                continue;
            }
            if (!File.Exists(fullPath))
            {
                diagnostics.Add(Error("Package.Resolve.ArtifactMissing", artifact.ArtifactId,
                    "Built-in package artifact is missing."));
                continue;
            }
            if (artifact.Kind == "apiSurface")
            {
                try
                {
                    using var descriptor = JsonDocument.Parse(File.ReadAllBytes(fullPath));
                    var root = descriptor.RootElement;
                    var module = root.GetProperty("module").GetString() ?? "";
                    var surfaceId = root.GetProperty("surfaceId").GetString() ?? "";
                    if (root.GetProperty("schemaVersion").GetInt32() != 1 ||
                        string.IsNullOrWhiteSpace(surfaceId) ||
                        !manifest.Modules.Contains(module, StringComparer.Ordinal) ||
                        (!string.IsNullOrWhiteSpace(artifact.Module) && artifact.Module != module))
                    {
                        throw new InvalidOperationException(
                            "API surface schema, identity, or module is invalid.");
                    }
                    if (root.TryGetProperty("runtimeReadiness", out var readiness) &&
                        readiness.GetString() is not ("RuntimeBacked" or "ContractOnly"))
                    {
                        throw new InvalidOperationException(
                            "API surface runtimeReadiness must be RuntimeBacked or ContractOnly.");
                    }
                    if (root.GetProperty("runtimeReadiness").GetString() == "RuntimeBacked")
                    {
                        var implementation = root.GetProperty("runtimeImplementation");
                        RejectUnknown(implementation, fullPath,
                            ["implementationType", "managedReferenceArtifactId"],
                            diagnostics);
                        var implementationType =
                            implementation.GetProperty("implementationType").GetString() ?? "";
                        var owner = implementation.GetProperty(
                            "managedReferenceArtifactId").GetString() ?? "";
                        // The implementing class is whatever public type of the
                        // verified runtime bridge the surface names. Adding a
                        // built-in package needs no change to this resolver.
                        if (owner !=
                                "com.saga.gameplay.foundation.managed-reference" ||
                            !RuntimeBridgeTypes.HasPublicType(
                                runtimeBridge.Bytes, implementationType))
                            throw new InvalidOperationException(
                                "RuntimeBacked API surface must name a public class of the verified runtime bridge.");
                    }
                    var identities = new HashSet<string>(StringComparer.Ordinal);
                    foreach (var api in root.GetProperty("apis").EnumerateArray())
                    {
                        var apiId = api.GetProperty("apiId").GetString() ?? "";
                        if (string.IsNullOrWhiteSpace(apiId) || !identities.Add(apiId))
                        {
                            throw new InvalidOperationException(
                                "API surface API identities must be non-empty and unique.");
                        }
                    }
                }
                catch (Exception exception) when (
                    exception is JsonException or InvalidOperationException or KeyNotFoundException)
                {
                    diagnostics.Add(Error(
                        "Package.Resolve.ApiSurfaceInvalid",
                        artifact.ArtifactId,
                        exception.Message));
                    continue;
                }
            }
            var resolvedAssemblyPath = "";
            var targetFramework = "";
            var runtimeCompatibility = "";
            if (artifact.Kind == "managedReference")
            {
                try
                {
                    using var descriptor = JsonDocument.Parse(File.ReadAllBytes(fullPath));
                    var descriptorRoot = descriptor.RootElement;
                    targetFramework = descriptorRoot.GetProperty("targetFramework").GetString() ?? "";
                    runtimeCompatibility = descriptorRoot.GetProperty("runtimeCompatibility").GetString() ?? "";
                    var assemblyName = descriptorRoot.GetProperty("assemblyName").GetString() ?? "";
                    if (targetFramework != "net10.0" || runtimeCompatibility != EngineVersion ||
                        assemblyName != "SagaScript.RuntimeBridge")
                        throw new InvalidOperationException("Managed reference framework, runtime, or assembly identity is unsupported.");
                    if (runtimeBridge.Bytes.Length == 0 || string.IsNullOrWhiteSpace(runtimeBridge.Hash))
                        throw new InvalidOperationException("The resolved runtime bridge assembly is missing.");
                    resolvedAssemblyPath = $"references/{artifact.ArtifactId}/{assemblyName}.dll";
                }
                catch (Exception exception) when (exception is JsonException or InvalidOperationException or KeyNotFoundException)
                {
                    diagnostics.Add(Error("Package.Resolve.ManagedReferenceInvalid", artifact.ArtifactId, exception.Message));
                    continue;
                }
            }
            artifacts.Add(new LockedArtifact
            {
                ArtifactId = artifact.ArtifactId,
                Kind = artifact.Kind,
                DistributionPath = Normalize(artifact.Path),
                ArtifactHash = CanonicalJson.HashFile(fullPath),
                ResolvedAssemblyLogicalPath = resolvedAssemblyPath,
                TargetFramework = targetFramework,
                RuntimeCompatibility = runtimeCompatibility,
                Trust = manifest.Trust,
            });
        }
        packages.Add(new LockedPackage
        {
            PackageId = manifest.PackageId,
            Version = manifest.Version,
            SourceIdentity = $"builtin://{manifest.PackageId}@{manifest.Version}",
            SourceHash = CanonicalJson.HashFile(manifestPath),
            Trust = manifest.Trust,
            License = manifest.License,
            Origin = manifest.Origin,
            Modules = intent.Modules.OrderBy(item => item, StringComparer.Ordinal).ToArray(),
            Artifacts = artifacts.ToArray(),
            RequiredBy = requiredBy,
        });
    }

    private static void ValidateRuntimeBackedOwnership(
        IReadOnlyList<LockedPackage> packages, string distributionRoot,
        List<ProjectDiagnostic> diagnostics)
    {
        var managedReferences = packages.SelectMany(item => item.Artifacts)
            .Where(item => item.Kind == "managedReference")
            .Select(item => item.ArtifactId).ToHashSet(StringComparer.Ordinal);
        foreach (var surface in packages.SelectMany(item => item.Artifacts)
                     .Where(item => item.Kind == "apiSurface"))
        {
            try
            {
                using var descriptor = JsonDocument.Parse(File.ReadAllBytes(
                    Path.Combine(distributionRoot, surface.DistributionPath)));
                var root = descriptor.RootElement;
                if (root.GetProperty("runtimeReadiness").GetString() !=
                    "RuntimeBacked") continue;
                var owner = root.GetProperty("runtimeImplementation")
                    .GetProperty("managedReferenceArtifactId").GetString() ?? "";
                if (!managedReferences.Contains(owner))
                    diagnostics.Add(Error("Package.Resolve.RuntimeOwnerMissing",
                        surface.ArtifactId,
                        "RuntimeBacked surface requires its locked managed-reference owner."));
            }
            catch (Exception exception) when (exception is IOException or
                                               JsonException or KeyNotFoundException)
            {
                diagnostics.Add(Error("Package.Resolve.RuntimeOwnerInvalid",
                    surface.ArtifactId, exception.Message));
            }
        }
    }

    private static PackageResolutionReport Report(string command, VerifiedPackageGraph graph,
        string lockPath, string generatedRoot, IEnumerable<SagaProjectKit.Core.ProjectDiagnostic> diagnostics)
    {
        var sorted = Sort(diagnostics);
        return new PackageResolutionReport
        {
            Command = command,
            Status = graph.Passed && sorted.All(item => item.Severity != "Error") ? "Passed" : "Failed",
            ProjectId = graph.Lock.ProjectId,
            ProjectHash = graph.Lock.ProjectHash,
            IntentHash = graph.Lock.IntentHash,
            GraphHash = graph.Lock.GraphHash,
            RuntimeBridgeHash = graph.RuntimeBridge.Hash,
            LockPath = Normalize(lockPath),
            GeneratedOutputRoot = Normalize(generatedRoot),
            Diagnostics = sorted,
        };
    }

    private static string ResolveEngineRoot(string input)
    {
        if (!string.IsNullOrWhiteSpace(input))
            return Path.GetFullPath(input);
        var cursor = new DirectoryInfo(Directory.GetCurrentDirectory());
        while (cursor is not null)
        {
            if (Directory.Exists(Path.Combine(cursor.FullName, "Engine", "Distribution")))
                return cursor.FullName;
            cursor = cursor.Parent;
        }
        return Directory.GetCurrentDirectory();
    }

    private static void RejectUnknown(JsonElement value, string path, IReadOnlyList<string> allowed,
        List<SagaProjectKit.Core.ProjectDiagnostic> diagnostics)
    {
        if (value.ValueKind != JsonValueKind.Object)
            return;
        foreach (var property in value.EnumerateObject().Where(item => !allowed.Contains(item.Name, StringComparer.Ordinal)))
            diagnostics.Add(Error("Package.Resolve.UnknownField", path + "#" + property.Name,
                "Unknown package manifest field."));
    }

    private static List<SagaProjectKit.Core.ProjectDiagnostic> Sort(
        IEnumerable<SagaProjectKit.Core.ProjectDiagnostic> diagnostics) => diagnostics
        .OrderByDescending(item => item.Severity == "Error")
        .ThenBy(item => item.Code, StringComparer.Ordinal)
        .ThenBy(item => item.Path, StringComparer.Ordinal)
        .ThenBy(item => item.Message, StringComparer.Ordinal).ToList();

    private static SagaProjectKit.Core.ProjectDiagnostic Error(string code, string path, string message) => new()
    {
        Code = code,
        Path = Normalize(path),
        Message = message,
    };

    private static string Normalize(string value) => value.Replace('\\', '/');
}
