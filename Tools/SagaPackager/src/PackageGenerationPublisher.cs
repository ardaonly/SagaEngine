// SPDX-License-Identifier: MPL-2.0

using System.Text.Json;
using System.Text.Json.Nodes;
using SagaProjectKit.Core;

namespace SagaPackager;

internal static class PackageGenerationPublisher
{
    // Resolution pins the logical contract. Only a generation pins bytes.
    internal static byte[] ReferenceManifest(VerifiedPackageGraph graph) =>
        CanonicalJson.Serialize(new
        {
            schemaVersion = 1, graph.Lock.ProjectId, graph.Lock.ProjectHash, graph.Lock.GraphHash,
            references = graph.Lock.Packages.SelectMany(package => package.Artifacts)
                .Where(item => item.Kind == "managedReference")
                .OrderBy(item => item.ArtifactId, StringComparer.Ordinal)
                .Select(item => new
                {
                    item.ArtifactId, item.Kind, item.DistributionPath, item.ArtifactHash,
                    item.ResolvedAssemblyLogicalPath, resolvedAssemblyHash = graph.RuntimeBridge.Hash,
                    item.TargetFramework, item.RuntimeCompatibility, item.Trust,
                }).ToArray(),
        });

    public static void Publish(VerifiedPackageGraph graph, string lockPath,
        string outputRoot, string runtimeBridgePath, bool publishLock)
    {
        if (string.IsNullOrWhiteSpace(outputRoot))
            throw new InvalidOperationException(
                "--generated-out is required for package resolution.");
        var root = Path.GetFullPath(outputRoot);
        Directory.CreateDirectory(root);
        using var writer = new FileStream(Path.Combine(root, ".publication.lock"),
            FileMode.OpenOrCreate, FileAccess.ReadWrite, FileShare.None);
        WaitForRuntimeBridgePublicationBarrier();
        VerifyRuntimeBridgePublicationInput(graph, runtimeBridgePath);
        var staging = Path.Combine(Path.GetDirectoryName(root)!,
            $".{Path.GetFileName(root)}.saga-staging-{Guid.NewGuid():N}");
        var artifacts = graph.Lock.Packages.SelectMany(package => package.Artifacts).ToArray();
        var common = new { schemaVersion = 1, projectId = graph.Lock.ProjectId,
            projectHash = graph.Lock.ProjectHash, graphHash = graph.Lock.GraphHash };
        // Runtime checks the two locks byte-for-byte. Preserve the project's
        // actual encoding on refresh, including a Windows checkout's line ends.
        var lockBytes = publishLock ? CanonicalJson.Serialize(graph.Lock) : File.ReadAllBytes(lockPath);
        if (!publishLock && !JsonNode.DeepEquals(JsonNode.Parse(lockBytes),
                JsonSerializer.SerializeToNode(graph.Lock, CanonicalJson.SerializerOptions)))
            throw new PackageResolutionException("Package.Generation.InputsChanged", lockPath,
                "The project lock changed after verification.");
        var files = new Dictionary<string, byte[]>(StringComparer.Ordinal)
        {
            ["SagaPackage.lock"] = lockBytes,
            ["csharp_references_v1.json"] = ReferenceManifest(graph),
        };
        var surfaces = artifacts.Where(item => item.Kind == "apiSurface")
            .OrderBy(item => item.ArtifactId, StringComparer.Ordinal).ToArray();
        files["api_surfaces_v1.json"] = CanonicalJson.Serialize(new
        {
            common.schemaVersion, common.projectId, common.projectHash,
            common.graphHash, surfaces,
        });
        files["visual_blocks_surfaces_v1.json"] = CanonicalJson.Serialize(new
        {
            common.schemaVersion, common.projectId, common.projectHash,
            common.graphHash, surfaces, projectionPolicy = "FilterRawAndInternal",
        });
        files["api_ownership_v1.json"] = BuildApiOwnershipCatalog(graph);
        if (graph.LocalData.Count != 0)
            files[LocalDataPackage.Output] = LocalDataPackage.Serialize(graph);
        if (graph.LocalCode.Count != 0)
        {
            files[LocalCodePackage.Output] = LocalCodePackage.Serialize(graph);
            foreach (var (path, bytes) in LocalCodePackage.GenerationFiles(graph))
                files[path] = bytes;
        }
        // A project without built-in packages has no Saga reference, so its
        // scripts compile against the base library only.
        var bridge = artifacts.SingleOrDefault(item => item.Kind == "managedReference");
        if (bridge is not null)
            files[bridge.ResolvedAssemblyLogicalPath] = graph.RuntimeBridge.Bytes;
        var entries = files.OrderBy(item => item.Key, StringComparer.Ordinal)
            .Select(item => new { path = item.Key,
                hash = CanonicalJson.Hash(item.Value) }).ToArray();
        var generationHash = CanonicalJson.Hash(CanonicalJson.Serialize(new
            { graphHash = graph.Lock.GraphHash, files = entries }));
        var generationId = generationHash["sha256:".Length..];
        var generationManifest = CanonicalJson.Serialize(new
        {
            schemaVersion = 1, generationId, generationHash,
            graphHash = graph.Lock.GraphHash, projectId = graph.Lock.ProjectId,
            projectHash = graph.Lock.ProjectHash, files = entries,
        });
        files["generation.json"] = generationManifest;
        byte[]? priorLock = publishLock && File.Exists(lockPath)
            ? File.ReadAllBytes(lockPath) : null;
        var currentPath = Path.Combine(root, "manifests", "current.json");
        var lockWritten = false;
        try
        {
            Directory.CreateDirectory(staging);
            var writeIndex = 0;
            foreach (var file in files.OrderBy(item => item.Key, StringComparer.Ordinal))
            {
                var target = Path.Combine(staging, file.Key);
                Directory.CreateDirectory(Path.GetDirectoryName(target)!);
                File.WriteAllBytes(target, file.Value);
                if (CanonicalJson.HashFile(target) != CanonicalJson.Hash(file.Value))
                    throw new InvalidOperationException(
                        "Staged package generation hash verification failed.");
                InjectFailure($"after-write-{++writeIndex}");
            }
            LocalDataPackage.CheckSources(graph);
            LocalCodePackage.CheckSources(graph);
            InjectFailure("before-generation-publish");
            var finalGeneration = Path.Combine(root, "generations", GenerationPaths.DirectoryName(generationId));
            Directory.CreateDirectory(Path.GetDirectoryName(finalGeneration)!);
            if (!Directory.Exists(finalGeneration)) Directory.Move(staging, finalGeneration);
            else VerifyExistingGeneration(finalGeneration, files);
            VerifyRuntimeBridgePublicationInput(graph, runtimeBridgePath);
            if (!publishLock && (!File.Exists(lockPath) ||
                !File.ReadAllBytes(lockPath).AsSpan().SequenceEqual(files["SagaPackage.lock"])))
                throw new PackageResolutionException("Package.Generation.InputsChanged", lockPath,
                    "The project lock changed before publication. Verify it and retry.");
            if (publishLock)
            {
                AtomicWrite(lockPath, files["SagaPackage.lock"]);
                lockWritten = true;
            }
            InjectFailure("before-current-publish");
            AtomicWrite(currentPath, CanonicalJson.Serialize(new
            {
                schemaVersion = 1, generationId, generationHash,
                graphHash = graph.Lock.GraphHash, projectId = graph.Lock.ProjectId,
                projectHash = graph.Lock.ProjectHash,
                generationManifestPath = $"generations/{GenerationPaths.DirectoryName(generationId)}/generation.json",
                generationManifestHash = CanonicalJson.Hash(generationManifest),
            }));
        }
        catch
        {
            if (lockWritten) Restore(lockPath, priorLock);
            throw;
        }
        finally
        {
            if (Directory.Exists(staging)) Directory.Delete(staging, recursive: true);
        }
    }

    private static void VerifyExistingGeneration(string directory, Dictionary<string, byte[]> expected)
    {
        // Never repair a published generation in place. Its readers may still be using it.
        var pending = new Stack<string>();
        pending.Push(directory);
        var remaining = new HashSet<string>(expected.Keys, StringComparer.Ordinal);
        while (pending.TryPop(out var current))
        {
            if ((File.GetAttributes(current) & FileAttributes.ReparsePoint) != 0)
                throw new InvalidDataException($"Linked generation entry: {current}");
            if (Directory.Exists(current))
            {
                foreach (var entry in Directory.EnumerateFileSystemEntries(current))
                    pending.Push(entry);
                continue;
            }
            var key = Path.GetRelativePath(directory, current).Replace('\\', '/');
            if (!remaining.Remove(key) || CanonicalJson.HashFile(current) != CanonicalJson.Hash(expected[key]))
                throw new InvalidDataException($"Unexpected or corrupt generation file: {key}");
        }
        if (remaining.Count != 0)
            throw new InvalidDataException($"Incomplete package generation: {directory}");
    }

    private static byte[] BuildApiOwnershipCatalog(VerifiedPackageGraph graph)
    {
        var entries = new List<object>();
        // The foundation assembly also contains optional APIs. Removing the
        // last module must leave their symbols disabled, not unowned.
        var selected = graph.Lock.Packages
            .Where(package => package.Trust == "TrustedEngineDistribution")
            .ToDictionary(package => package.PackageId, StringComparer.Ordinal);
        var bridge = graph.Lock.Packages.SelectMany(package => package.Artifacts)
            .SingleOrDefault(artifact => artifact.Kind == "managedReference");
        var packages = Path.Combine(graph.DistributionRoot, "Packages");
        var ids = Directory.EnumerateDirectories(packages)
            .Select(directory => Path.GetFileName(directory))
            .Union(selected.Keys, StringComparer.Ordinal)
            .Order(StringComparer.Ordinal);
        foreach (var id in ids)
        {
            selected.TryGetValue(id, out var package);
            var version = graph.Lock.EngineVersion;
            var manifestPath = Path.Combine(packages, id, version, "package.json");
            if (package is null && !File.Exists(manifestPath)) continue;
            var manifest = JsonSerializer.Deserialize<BuiltinPackageManifest>(
                File.ReadAllBytes(manifestPath), CanonicalJson.SerializerOptions)
                ?? throw new PackageResolutionException(
                    "Package.Ownership.ManifestInvalid", manifestPath,
                    "Package manifest could not be loaded for API ownership.");
            if (manifest.SchemaVersion != 1 || manifest.PackageId != id ||
                manifest.Version != version || manifest.Trust != "TrustedEngineDistribution")
                throw new PackageResolutionException("Package.Ownership.ManifestInvalid",
                    manifestPath, "Built-in package identity or trust does not match the distribution.");
            foreach (var artifact in manifest.Artifacts
                         .Where(item => item.Kind == "apiSurface")
                         .OrderBy(item => item.ArtifactId, StringComparer.Ordinal))
            {
                if (!ProjectLoader.IsProjectRelative(artifact.Path) ||
                    !artifact.Path.StartsWith($"Packages/{id}/{version}/", StringComparison.Ordinal))
                    throw new PackageResolutionException("Package.Ownership.PathInvalid",
                        manifestPath, "API surface must be inside its built-in package.");
                var descriptorPath = Path.Combine(graph.DistributionRoot, artifact.Path);
                using var descriptor = JsonDocument.Parse(File.ReadAllBytes(descriptorPath));
                var root = descriptor.RootElement;
                // An unselected package can only restrict symbols already
                // supplied by this bridge. It never contributes a reference.
                if (package is null && (bridge is null ||
                    root.GetProperty("runtimeReadiness").GetString() != "RuntimeBacked" ||
                     root.GetProperty("runtimeImplementation").GetProperty(
                         "managedReferenceArtifactId").GetString() != bridge.ArtifactId))
                    continue;
                var module = root.GetProperty("module").GetString() ?? "";
                var surface = root.GetProperty("surfaceId").GetString() ?? "";
                var enabled = package is not null &&
                    package.Modules.Contains(module, StringComparer.Ordinal);
                foreach (var api in root.GetProperty("apis").EnumerateArray())
                {
                    var documentationId = api.TryGetProperty("documentationId",
                        out var documentation) ? documentation.GetString() ?? "" : "";
                    if (string.IsNullOrWhiteSpace(documentationId))
                        throw new PackageResolutionException(
                            "Package.Ownership.DocumentationIdMissing", descriptorPath,
                            "Every package-owned API requires an explicit Roslyn documentation ID.");
                    entries.Add(new
                    {
                        documentationId,
                        apiId = api.GetProperty("apiId").GetString() ?? "",
                        surface, module, packageId = id, packageVersion = version,
                        capability = api.GetProperty("capability").GetString() ?? "",
                        projection = api.GetProperty("blockProjection").GetString() ?? "",
                        enabled,
                    });
                }
            }
        }
        return CanonicalJson.Serialize(new
        {
            schemaVersion = 1, projectId = graph.Lock.ProjectId,
            projectHash = graph.Lock.ProjectHash, graphHash = graph.Lock.GraphHash,
            generationIdentity = graph.Lock.GraphHash, symbols = entries,
        });
    }

    private static void VerifyRuntimeBridgePublicationInput(
        VerifiedPackageGraph graph, string runtimeBridgePath)
    {
        if (graph.RuntimeBridge.Bytes.Length == 0 ||
            CanonicalJson.Hash(graph.RuntimeBridge.Bytes) != graph.RuntimeBridge.Hash)
            throw new PackageResolutionException(
                "Package.Resolve.RuntimeBridgeDependencyMismatch", runtimeBridgePath,
                "RuntimeBridge bytes changed after the toolchain snapshot was taken.");
        string currentHash;
        try { currentHash = CanonicalJson.HashFile(runtimeBridgePath); }
        catch (Exception exception) when (exception is IOException or UnauthorizedAccessException)
        {
            throw new PackageResolutionException("Package.Resolve.RuntimeBridgeStale",
                runtimeBridgePath, exception.Message);
        }
        if (currentHash != graph.RuntimeBridge.Hash)
            throw new PackageResolutionException("Package.Resolve.RuntimeBridgeStale",
                runtimeBridgePath,
                "RuntimeBridge source changed after graph verification; no generation was published.");
    }

    private static void WaitForRuntimeBridgePublicationBarrier()
    {
        var barrier = Environment.GetEnvironmentVariable("SAGAPACK_RUNTIME_BRIDGE_BARRIER");
        if (string.IsNullOrWhiteSpace(barrier)) return;
        File.WriteAllText(barrier + ".reached", "reached\n");
        var deadline = DateTime.UtcNow.AddSeconds(30);
        while (!File.Exists(barrier + ".release"))
        {
            if (DateTime.UtcNow >= deadline)
                throw new PackageResolutionException(
                    "Package.Resolve.PublicationBarrierTimeout", barrier,
                    "RuntimeBridge publication test barrier timed out.");
            Thread.Sleep(10);
        }
    }

    private static void InjectFailure(string stage)
    {
        if (Environment.GetEnvironmentVariable("SAGAPACK_FAIL_STAGE") == stage)
            throw new InvalidOperationException(
                $"Injected package publication failure at {stage}.");
    }

    private static void Restore(string path, byte[]? bytes)
    {
        if (bytes is not null) AtomicWrite(path, bytes);
        else if (File.Exists(path)) File.Delete(path);
    }

    private static void AtomicWrite(string path, byte[] bytes)
    {
        var full = Path.GetFullPath(path);
        Directory.CreateDirectory(Path.GetDirectoryName(full)!);
        var temporary = full + $".{Guid.NewGuid():N}.tmp";
        try
        {
            File.WriteAllBytes(temporary, bytes);
            File.Move(temporary, full, overwrite: true);
        }
        finally { if (File.Exists(temporary)) File.Delete(temporary); }
    }
}
