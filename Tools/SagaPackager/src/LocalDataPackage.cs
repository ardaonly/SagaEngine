// SPDX-License-Identifier: MPL-2.0

using System.Text.Json;
using System.Text.RegularExpressions;
using SagaProjectKit.Core;

namespace SagaPackager;

// A local library is one bounded data document. Its values are never treated
// as script paths, assemblies, analyzers or declarations of engine APIs.
internal sealed record LocalDataPackage(LockedPackage Package,
    IReadOnlyDictionary<string, JsonElement> Selected, IReadOnlyList<string> AvailableModules)
{
    internal const string Trust = "ProjectLocalData";
    internal const string Output = "local_data_v1.json";
    private const int MaxBytes = 1024 * 1024;

    internal static LocalDataPackage Load(string projectRoot, ProjectDependency intent) =>
        Read(projectRoot, intent.PackageId, intent);

    // Discovery shares the resolver's parser. It never selects a module or keeps its payload.
    internal static LocalDataPackage Discover(string projectRoot, string id) =>
        Read(projectRoot, id, null);

    internal static void CheckIdentity(string id, ProjectDependency? intent)
    {
        if (string.IsNullOrEmpty(id) || id.Length > 100 ||
            !Regex.IsMatch(id, @"\A[a-z][a-z0-9]*(?:[.-][a-z0-9]+)+\z") ||
            id.StartsWith("com.saga.", StringComparison.Ordinal) || id == "com.saga" ||
            Regex.IsMatch(id, @"\A(con|prn|aux|nul|com[0-9]|lpt[0-9])\.") ||
            (intent is not null && intent.Source != $"local:Packages/{id}"))
            throw new InvalidDataException("Expected local:Packages/<packageId> with a non-engine ID.");
    }

    // A local package is either a data library or a code package. Both share
    // the folder rules; only the manifest's kind decides which reader runs.
    internal static bool IsCode(string projectRoot, string id)
    {
        CheckIdentity(id, null);
        using var document = JsonDocument.Parse(ReadManifest(projectRoot, id),
            new JsonDocumentOptions { MaxDepth = 32 });
        return document.RootElement.ValueKind == JsonValueKind.Object &&
            document.RootElement.TryGetProperty("kind", out var kind) &&
            kind.ValueKind == JsonValueKind.String && kind.GetString() == "code";
    }

    private static LocalDataPackage Read(string projectRoot, string id, ProjectDependency? intent)
    {
        CheckIdentity(id, intent);
        if (intent?.Permissions is not null)
            throw new InvalidDataException("A data library runs no code and takes no permissions.");
        var bytes = ReadManifest(projectRoot, id);
        using var document = JsonDocument.Parse(bytes, new JsonDocumentOptions { MaxDepth = 32 });
        var root = document.RootElement;
        CheckProperties(root);
        if (root.ValueKind != JsonValueKind.Object || root.EnumerateObject().Any(p =>
            p.Name is not ("schemaVersion" or "kind" or "packageId" or "version" or
                "license" or "origin" or "modules")))
            throw new InvalidDataException("Unexpected local package field or shape.");
        var version = Required(root, "version");
        if (!Regex.IsMatch(version, @"\A(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\z"))
            throw new InvalidDataException("A local package requires an exact major.minor.patch version.");
        if (!root.TryGetProperty("schemaVersion", out var schema) ||
            schema.ValueKind != JsonValueKind.Number || !schema.TryGetInt32(out var number) ||
            number != 1 || Required(root, "kind") != "data" || Required(root, "packageId") != id ||
            (intent is not null && version != intent.Version))
            throw new InvalidDataException("Local package schema, kind, ID or version mismatch.");
        if (!root.TryGetProperty("modules", out var modules) || modules.ValueKind != JsonValueKind.Object)
            throw new InvalidDataException("Expected named JSON data modules.");
        var available = new List<string>();
        foreach (var module in modules.EnumerateObject())
        {
            if (!Regex.IsMatch(module.Name, @"\A[a-z][a-z0-9]*(?:[.-][a-z0-9]+)*\z") ||
                module.Value.ValueKind != JsonValueKind.Object)
                throw new InvalidDataException("Each module needs a stable ID and an object payload.");
            available.Add(module.Name);
        }
        if (available.Count == 0)
            throw new InvalidDataException("A data library must declare at least one module.");

        var selected = new SortedDictionary<string, JsonElement>(StringComparer.Ordinal);
        foreach (var name in intent?.Modules ?? Array.Empty<string>())
        {
            if (string.IsNullOrEmpty(name) || !modules.TryGetProperty(name, out var data) ||
                selected.ContainsKey(name))
                throw new InvalidDataException("Unknown or repeated local module.");
            selected.Add(name, data.Clone());
        }
        if (intent is not null && selected.Count == 0)
            throw new InvalidDataException("Select at least one local module.");
        return new LocalDataPackage(new LockedPackage
        {
            PackageId = id, Version = version, Modules = selected.Keys.ToArray(),
            SourceIdentity = $"local:Packages/{id}", SourceHash = CanonicalJson.Hash(bytes),
            Trust = Trust, License = Required(root, "license"), Origin = Required(root, "origin"),
        }, selected, available);
    }

    internal static string Required(JsonElement root, string key)
    {
        if (!root.TryGetProperty(key, out var item) || item.ValueKind != JsonValueKind.String ||
            item.GetString() is not { } value || string.IsNullOrWhiteSpace(value) ||
            value.Length > 256 || value.Any(char.IsControl))
            throw new InvalidDataException($"Missing or invalid {key}.");
        return value;
    }

    internal static void CheckProperties(JsonElement node)
    {
        if (node.ValueKind == JsonValueKind.Array)
        {
            foreach (var entry in node.EnumerateArray()) CheckProperties(entry);
        }
        if (node.ValueKind != JsonValueKind.Object) return;
        var keys = new HashSet<string>(StringComparer.Ordinal);
        foreach (var field in node.EnumerateObject())
        {
            if (!keys.Add(field.Name))
                throw new InvalidDataException("Duplicate JSON property in local package.");
            CheckProperties(field.Value);
        }
    }

    internal static byte[] ReadManifest(string projectRoot, string id)
    {
        var path = projectRoot;
        foreach (var component in new[] { "Packages", id, "package.json" })
        {
            path = Path.Combine(path, component);
            if ((File.GetAttributes(path) & FileAttributes.ReparsePoint) != 0)
                throw new InvalidDataException("Linked local package entries are not supported.");
        }
        using var input = File.OpenRead(path);
        var length = input.Length;
        if (length is < 1 or > MaxBytes)
            throw new InvalidDataException("Local package size must be between 1 byte and 1 MiB.");
        var bytes = new byte[(int)length];
        input.ReadExactly(bytes);
        if (input.ReadByte() != -1)
            throw new InvalidDataException("The package changed while being read.");
        return bytes;
    }

    internal static void CheckSources(VerifiedPackageGraph graph)
    {
        foreach (var local in graph.LocalData)
        {
            var package = local.Package;
            var bytes = ReadManifest(graph.Project.ProjectRoot, package.PackageId);
            if (CanonicalJson.Hash(bytes) != package.SourceHash)
                throw new PackageResolutionException("Package.Local.Changed", package.PackageId,
                    "A local library changed during publication. Resolve again.");
        }
    }

    internal static byte[] Serialize(VerifiedPackageGraph graph) =>
        CanonicalJson.Serialize(new
        {
            schemaVersion = 1, graph.Lock.ProjectId, graph.Lock.ProjectHash, graph.Lock.GraphHash,
            packages = graph.LocalData.OrderBy(item => item.Package.PackageId, StringComparer.Ordinal)
                .Select(item => new
                {
                    item.Package.PackageId, item.Package.Version, item.Package.SourceHash,
                    modules = item.Selected,
                }).ToArray(),
        });
}
