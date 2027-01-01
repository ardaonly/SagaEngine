// SPDX-License-Identifier: MPL-2.0

using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;
using SagaProjectKit.Core;

namespace SagaPackager;

internal sealed record LocalCodeModule(string Id, string Level, string Namespace,
    string Sources, string Description, string Example);

internal sealed record LocalCodeFile(string Module, string Path, byte[] Bytes, string Hash);

// A project code package carries its own C# source. The resolver only pins
// and copies that source. SagaScript compiles it with the project under the
// restricted package profile and checks what it may use.
internal sealed record LocalCodePackage(LockedPackage Package, string DisplayName,
    string Description, IReadOnlyList<string> Permissions,
    IReadOnlyList<LocalCodeModule> Modules, IReadOnlyList<LocalCodeFile> Files)
{
    internal const string Trust = "ProjectLocalCode";
    internal const string Output = "package_code_v1.json";
    internal const string FilesFolder = "package_code";
    internal static readonly string[] KnownPermissions = ["files", "network", "reflection"];
    private const int MaxFiles = 256;
    private const int MaxFileBytes = 512 * 1024;
    private const int MaxTotalBytes = 4 * 1024 * 1024;

    internal IEnumerable<string> AvailableModules => Modules.Select(item => item.Id);

    internal static LocalCodePackage Load(string projectRoot, ProjectDependency intent) =>
        Read(projectRoot, intent.PackageId, intent);

    internal static LocalCodePackage Discover(string projectRoot, string id) =>
        Read(projectRoot, id, null);

    private static LocalCodePackage Read(string projectRoot, string id, ProjectDependency? intent)
    {
        LocalDataPackage.CheckIdentity(id, intent);
        var bytes = LocalDataPackage.ReadManifest(projectRoot, id);
        using var document = JsonDocument.Parse(bytes, new JsonDocumentOptions { MaxDepth = 32 });
        var root = document.RootElement;
        LocalDataPackage.CheckProperties(root);
        Only(root, "package", "schemaVersion", "kind", "packageId", "version", "displayName",
            "description", "license", "origin", "permissions", "modules");
        if (!root.TryGetProperty("schemaVersion", out var schema) ||
            schema.ValueKind != JsonValueKind.Number || !schema.TryGetInt32(out var number) ||
            number != 2 || LocalDataPackage.Required(root, "kind") != "code" ||
            LocalDataPackage.Required(root, "packageId") != id)
            throw new InvalidDataException("A code package needs schemaVersion 2, kind code and its folder's ID.");
        var version = LocalDataPackage.Required(root, "version");
        if (!Regex.IsMatch(version, @"\A(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\z"))
            throw new InvalidDataException("A local package requires an exact major.minor.patch version.");
        if (intent is not null && version != intent.Version)
            throw new InvalidDataException("Local package version does not match the project.");

        var permissions = ReadPermissions(root);
        var modules = ReadModules(root);
        var files = ReadFiles(projectRoot, id, modules);

        var selected = new SortedSet<string>(StringComparer.Ordinal);
        foreach (var name in intent?.Modules ?? Array.Empty<string>())
        {
            if (string.IsNullOrEmpty(name) || modules.All(item => item.Id != name) ||
                !selected.Add(name))
                throw new InvalidDataException("Unknown or repeated package module.");
        }
        if (intent is not null)
        {
            if (selected.Count == 0)
                throw new InvalidDataException("Select at least one package module.");
            if (!modules.Any(item => item.Level == "high" && selected.Contains(item.Id)))
                throw new PackageCodeException("Package.Code.HighLevelRequired",
                    "Add the package's easy level first. More control builds on it.");
            var granted = (intent.Permissions ?? Array.Empty<string>())
                .Order(StringComparer.Ordinal).ToArray();
            if (granted.Distinct(StringComparer.Ordinal).Count() != granted.Length ||
                !granted.SequenceEqual(permissions, StringComparer.Ordinal))
                throw new PackageCodeException("Package.Code.PermissionNotGranted",
                    permissions.Count == 0
                        ? "This package asks for no permissions. Remove the permissions the project gives it."
                        : $"This package asks for: {string.Join(", ", permissions)}. Allow exactly these when you add it.");
        }

        var sourceHash = CanonicalJson.Hash(CanonicalJson.Serialize(new
        {
            manifestHash = CanonicalJson.Hash(bytes),
            files = files.Select(item => new { path = item.Path, hash = item.Hash }).ToArray(),
        }));
        return new LocalCodePackage(new LockedPackage
        {
            PackageId = id, Version = version, Modules = selected.ToArray(),
            SourceIdentity = $"local:Packages/{id}", SourceHash = sourceHash,
            Trust = Trust, License = LocalDataPackage.Required(root, "license"),
            Origin = LocalDataPackage.Required(root, "origin"),
        }, LocalDataPackage.Required(root, "displayName"), Optional(root, "description"),
            permissions, modules, files);
    }

    private static IReadOnlyList<string> ReadPermissions(JsonElement root)
    {
        if (!root.TryGetProperty("permissions", out var value)) return [];
        if (value.ValueKind != JsonValueKind.Array)
            throw new InvalidDataException("permissions must be a list.");
        var result = new SortedSet<string>(StringComparer.Ordinal);
        foreach (var item in value.EnumerateArray())
        {
            var name = item.ValueKind == JsonValueKind.String ? item.GetString() ?? "" : "";
            if (!KnownPermissions.Contains(name, StringComparer.Ordinal) || !result.Add(name))
                throw new InvalidDataException(
                    "A package may ask only for files, network or reflection, each once.");
        }
        return result.ToArray();
    }

    private static IReadOnlyList<LocalCodeModule> ReadModules(JsonElement root)
    {
        if (!root.TryGetProperty("modules", out var modules) || modules.ValueKind != JsonValueKind.Object)
            throw new InvalidDataException("Expected named code modules.");
        var result = new List<LocalCodeModule>();
        foreach (var module in modules.EnumerateObject())
        {
            if (!Regex.IsMatch(module.Name, @"\A[a-z][a-z0-9]*(?:[.-][a-z0-9]+)*\z") ||
                module.Value.ValueKind != JsonValueKind.Object)
                throw new InvalidDataException("Each module needs a stable ID and an object.");
            var value = module.Value;
            Only(value, module.Name, "level", "namespace", "sources", "description", "example");
            var level = LocalDataPackage.Required(value, "level");
            if (level is not ("high" or "low"))
                throw new InvalidDataException($"Module {module.Name} level must be high or low.");
            var ns = LocalDataPackage.Required(value, "namespace");
            if (!Regex.IsMatch(ns, @"\A[A-Z][A-Za-z0-9_]*(?:\.[A-Z][A-Za-z0-9_]*)*\z") ||
                ns.Split('.')[0] is "SagaEngine" or "System" or "Microsoft" or "Saga")
                throw new InvalidDataException(
                    $"Module {module.Name} needs its own C# namespace, outside Saga, System and Microsoft.");
            var sources = LocalDataPackage.Required(value, "sources");
            if (!Regex.IsMatch(sources, @"\A[A-Za-z0-9_-]+(?:/[A-Za-z0-9_-]+)*\z"))
                throw new InvalidDataException(
                    $"Module {module.Name} sources must be a folder inside the package.");
            result.Add(new LocalCodeModule(module.Name, level, ns, sources,
                Optional(value, "description"), Optional(value, "example")));
        }
        if (!result.Any(item => item.Level == "high"))
            throw new PackageCodeException("Package.Code.HighLevelRequired",
                "A package needs at least one easy (high level) module.");
        if (result.Select(item => item.Namespace).Distinct(StringComparer.Ordinal).Count() != result.Count)
            throw new InvalidDataException("Each module needs its own namespace.");
        foreach (var module in result)
            if (result.Any(other => other != module && (other.Sources == module.Sources ||
                    other.Sources.StartsWith(module.Sources + "/", StringComparison.Ordinal))))
                throw new InvalidDataException("Module source folders must not share or nest files.");
        return result.OrderBy(item => item.Id, StringComparer.Ordinal).ToArray();
    }

    private static IReadOnlyList<LocalCodeFile> ReadFiles(string projectRoot, string id,
        IReadOnlyList<LocalCodeModule> modules)
    {
        var packageRoot = Path.GetFullPath(Path.Combine(projectRoot, "Packages", id));
        var files = new List<LocalCodeFile>();
        var total = 0L;
        foreach (var module in modules)
        {
            var folder = new DirectoryInfo(Path.Combine(packageRoot,
                module.Sources.Replace('/', Path.DirectorySeparatorChar)));
            var walk = folder;
            while (walk is not null && walk.FullName.Length >= packageRoot.Length)
            {
                if (walk.Exists && (walk.Attributes & FileAttributes.ReparsePoint) != 0)
                    throw new InvalidDataException("Linked package folders are not supported.");
                walk = walk.Parent;
            }
            if (!folder.Exists)
                throw new InvalidDataException($"Module {module.Id} source folder {module.Sources} is missing.");
            var count = 0;
            foreach (var file in Walk(folder))
            {
                var relative = Path.GetRelativePath(packageRoot, file.FullName)
                    .Replace(Path.DirectorySeparatorChar, '/');
                if (!Regex.IsMatch(relative, @"\A[A-Za-z0-9_-]+(?:/[A-Za-z0-9_-]+)*/[A-Za-z0-9_.-]+\.cs\z"))
                    throw new InvalidDataException($"Package source {relative} needs a plain file name.");
                if (file.Length is < 1 or > MaxFileBytes)
                    throw new InvalidDataException($"Package source {relative} must be between 1 byte and 512 KiB.");
                using var input = file.OpenRead();
                var bytes = new byte[(int)input.Length];
                input.ReadExactly(bytes);
                if (input.ReadByte() != -1)
                    throw new InvalidDataException("A package source changed while being read.");
                try
                {
                    _ = new UTF8Encoding(false, true).GetString(bytes);
                }
                catch (DecoderFallbackException)
                {
                    throw new InvalidDataException($"Package source {relative} must be UTF-8 text.");
                }
                total += bytes.Length;
                files.Add(new LocalCodeFile(module.Id, relative, bytes, CanonicalJson.Hash(bytes)));
                count++;
            }
            if (count == 0)
                throw new InvalidDataException($"Module {module.Id} has no C# source files.");
        }
        if (files.Count > MaxFiles || total > MaxTotalBytes)
            throw new InvalidDataException("A code package may hold at most 256 C# files and 4 MiB.");
        return files.OrderBy(item => item.Path, StringComparer.Ordinal).ToArray();
    }

    private static IEnumerable<FileInfo> Walk(DirectoryInfo folder)
    {
        foreach (var entry in folder.EnumerateFileSystemInfos()
                     .OrderBy(item => item.Name, StringComparer.Ordinal))
        {
            if ((entry.Attributes & FileAttributes.ReparsePoint) != 0)
                throw new InvalidDataException("Linked package entries are not supported.");
            if (entry is DirectoryInfo child)
                foreach (var file in Walk(child)) yield return file;
            else if (entry is FileInfo file &&
                     file.Extension.Equals(".cs", StringComparison.Ordinal))
                yield return file;
        }
    }

    private static string Optional(JsonElement root, string key) =>
        root.TryGetProperty(key, out _) ? LocalDataPackage.Required(root, key) : "";

    private static void Only(JsonElement value, string owner, params string[] allowed)
    {
        if (value.ValueKind != JsonValueKind.Object ||
            value.EnumerateObject().Any(item => !allowed.Contains(item.Name, StringComparer.Ordinal)))
            throw new InvalidDataException($"Unexpected field in {owner}.");
    }

    internal static void CheckSources(VerifiedPackageGraph graph)
    {
        foreach (var local in graph.LocalCode)
        {
            var package = local.Package;
            var again = Discover(graph.Project.ProjectRoot, package.PackageId);
            if (again.Package.SourceHash != package.SourceHash)
                throw new PackageResolutionException("Package.Local.Changed", package.PackageId,
                    "A code package changed during publication. Resolve again.");
        }
    }

    internal static string GenerationPath(string packageId, string path) =>
        $"{FilesFolder}/{packageId}/{path}";

    // The generation keeps an exact copy of every pinned source. The script
    // worker reads only these copies, after checking them against generation.json.
    internal static IEnumerable<KeyValuePair<string, byte[]>> GenerationFiles(VerifiedPackageGraph graph) =>
        graph.LocalCode.SelectMany(package => package.Files.Select(file =>
            new KeyValuePair<string, byte[]>(GenerationPath(package.Package.PackageId, file.Path), file.Bytes)));

    internal static byte[] Serialize(VerifiedPackageGraph graph) =>
        CanonicalJson.Serialize(new
        {
            schemaVersion = 1, graph.Lock.ProjectId, graph.Lock.ProjectHash, graph.Lock.GraphHash,
            packages = graph.LocalCode.OrderBy(item => item.Package.PackageId, StringComparer.Ordinal)
                .Select(item => new
                {
                    item.Package.PackageId, item.Package.Version, item.Package.SourceHash,
                    permissions = item.Permissions,
                    modules = item.Modules.Select(module => new
                    {
                        module = module.Id, level = module.Level, @namespace = module.Namespace,
                        enabled = item.Package.Modules.Contains(module.Id, StringComparer.Ordinal),
                    }).ToArray(),
                    files = item.Files.Select(file => new
                    {
                        module = file.Module,
                        path = GenerationPath(item.Package.PackageId, file.Path),
                        hash = file.Hash,
                    }).ToArray(),
                }).ToArray(),
        });
}

internal sealed class PackageCodeException(string code, string message)
    : InvalidOperationException(message)
{
    public string Code { get; } = code;
}
