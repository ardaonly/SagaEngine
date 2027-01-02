// SPDX-License-Identifier: MPL-2.0

using System.Text;
using System.Text.Json;
using Microsoft.CodeAnalysis;
using Microsoft.CodeAnalysis.CSharp;
using Microsoft.CodeAnalysis.CSharp.Syntax;
using SagaProjectKit.Core;

namespace SagaScript;

internal sealed record PackageCodeModule(string PackageId, string Module, string Level,
    string Namespace, bool Enabled);

internal sealed record PackageCodeFile(string PackageId, string Module, string FullPath,
    string DisplayPath);

// The C# that project code packages bring. Only the immutable copies in the
// selected package generation are read, after their hashes are checked.
internal sealed record PackageCodeSet(IReadOnlyList<PackageCodeModule> Modules,
    IReadOnlyList<PackageCodeFile> Files,
    IReadOnlyDictionary<string, IReadOnlyList<string>> Permissions)
{
    internal const string IndexName = "package_code_v1.json";
    internal const string Trust = "ProjectLocalCode";

    public static PackageCodeSet Empty { get; } = new([], [],
        new Dictionary<string, IReadOnlyList<string>>(StringComparer.Ordinal));

    public bool IsEmpty => Files.Count == 0;

    public static PackageCodeSet Load(ProjectWorkerRequest request,
        List<WorkerDiagnostic> diagnostics)
    {
        try
        {
            return Read(request);
        }
        catch (Exception exception) when (exception is IOException or JsonException or
                                           KeyNotFoundException or InvalidOperationException or
                                           InvalidDataException or UnauthorizedAccessException)
        {
            diagnostics.Add(new WorkerDiagnostic
            {
                Code = "Script.PackageCode.InputInvalid", Path = IndexName,
                Message = exception.Message,
            });
            return Empty;
        }
    }

    private static PackageCodeSet Read(ProjectWorkerRequest request) =>
        ReadGeneration(request.OwnershipCatalog.Path, request.PackageGenerationManifestHash,
            request.Project.ProjectId, request.PackageGraphHash,
            LockedCodePackages(request.PackageLock.Path));

    // The ownership catalog sits in the generation folder, next to the code
    // index. Without a lock, the generation's own hash ties it to the graph.
    public static PackageCodeSet ReadGeneration(string ownershipCatalogPath,
        string generationManifestHash, string projectId, string graphHash,
        HashSet<(string, string, string)>? lockedCode)
    {
        var generationRoot = Path.GetDirectoryName(Path.GetFullPath(ownershipCatalogPath))
            ?? throw new InvalidDataException("The package generation folder is unknown.");
        var manifestPath = Path.Combine(generationRoot, "generation.json");
        if (!File.Exists(manifestPath) ||
            CanonicalJson.HashFile(manifestPath) != generationManifestHash)
        {
            if (lockedCode is null || lockedCode.Count == 0) return Empty;
            throw new InvalidDataException("The package generation does not match the request.");
        }
        using var manifest = JsonDocument.Parse(File.ReadAllBytes(manifestPath));
        var entries = manifest.RootElement.GetProperty("files").EnumerateArray()
            .ToDictionary(item => item.GetProperty("path").GetString() ?? "",
                item => item.GetProperty("hash").GetString() ?? "", StringComparer.Ordinal);
        if (!entries.TryGetValue(IndexName, out var indexHash))
        {
            if (lockedCode is not null && lockedCode.Count != 0)
                throw new InvalidDataException("The locked code packages are missing from the package generation.");
            return Empty;
        }
        var indexPath = Path.Combine(generationRoot, IndexName);
        if (CanonicalJson.HashFile(indexPath) != indexHash)
            throw new InvalidDataException("The package code index changed after it was generated.");
        using var index = JsonDocument.Parse(File.ReadAllBytes(indexPath));
        var root = index.RootElement;
        if (root.GetProperty("schemaVersion").GetInt32() != 1 ||
            root.GetProperty("projectId").GetString() != projectId ||
            root.GetProperty("graphHash").GetString() != graphHash)
            throw new InvalidDataException("The package code index is not from this project's package graph.");

        var modules = new List<PackageCodeModule>();
        var files = new List<PackageCodeFile>();
        var permissions = new Dictionary<string, IReadOnlyList<string>>(StringComparer.Ordinal);
        var prefix = generationRoot.TrimEnd(Path.DirectorySeparatorChar) + Path.DirectorySeparatorChar;
        foreach (var package in root.GetProperty("packages").EnumerateArray())
        {
            var id = package.GetProperty("packageId").GetString() ?? "";
            var version = package.GetProperty("version").GetString() ?? "";
            var sourceHash = package.GetProperty("sourceHash").GetString() ?? "";
            if (lockedCode is not null && !lockedCode.Remove((id, version, sourceHash)))
                throw new InvalidDataException($"Code package {id} is not pinned by the project lock.");
            permissions[id] = package.GetProperty("permissions").EnumerateArray()
                .Select(item => item.GetString() ?? "").ToArray();
            foreach (var module in package.GetProperty("modules").EnumerateArray())
                modules.Add(new PackageCodeModule(id,
                    module.GetProperty("module").GetString() ?? "",
                    module.GetProperty("level").GetString() ?? "",
                    module.GetProperty("namespace").GetString() ?? "",
                    module.GetProperty("enabled").GetBoolean()));
            var folder = $"package_code/{id}/";
            foreach (var file in package.GetProperty("files").EnumerateArray())
            {
                var path = file.GetProperty("path").GetString() ?? "";
                var hash = file.GetProperty("hash").GetString() ?? "";
                var full = Path.GetFullPath(Path.Combine(generationRoot,
                    path.Replace('/', Path.DirectorySeparatorChar)));
                if (!path.StartsWith(folder, StringComparison.Ordinal) ||
                    !full.StartsWith(prefix, StringComparison.Ordinal) ||
                    !entries.TryGetValue(path, out var listed) || listed != hash ||
                    !File.Exists(full) || CanonicalJson.HashFile(full) != hash)
                    throw new InvalidDataException($"Package source {path} is missing or changed.");
                files.Add(new PackageCodeFile(id, file.GetProperty("module").GetString() ?? "",
                    full, $"Packages/{id}/{path[folder.Length..]}"));
            }
        }
        if (lockedCode is not null && lockedCode.Count != 0)
            throw new InvalidDataException("A locked code package is missing from the package generation.");
        return new PackageCodeSet(modules, files.OrderBy(item => item.DisplayPath,
            StringComparer.Ordinal).ToArray(), permissions);
    }

    private static HashSet<(string, string, string)> LockedCodePackages(string lockPath)
    {
        using var document = JsonDocument.Parse(File.ReadAllBytes(lockPath));
        return document.RootElement.GetProperty("packages").EnumerateArray()
            .Where(item => item.GetProperty("trust").GetString() == Trust)
            .Select(item => (item.GetProperty("packageId").GetString() ?? "",
                item.GetProperty("version").GetString() ?? "",
                item.GetProperty("sourceHash").GetString() ?? ""))
            .ToHashSet();
    }

    public IReadOnlyList<SyntaxTree> ParseTrees() => Files.Select(file =>
        CSharpSyntaxTree.ParseText(File.ReadAllText(file.FullPath, Encoding.UTF8),
            new CSharpParseOptions(LanguageVersion.Latest), file.DisplayPath)).ToArray();

    public bool IsPackagePath(string path) =>
        Files.Any(file => file.DisplayPath == path);

    // The module whose namespace is the longest match owns a name.
    public PackageCodeModule? OwnerOf(INamespaceSymbol? ns)
    {
        var name = ns is null || ns.IsGlobalNamespace ? "" : ns.ToDisplayString();
        return Modules.Where(module => name == module.Namespace ||
                name.StartsWith(module.Namespace + ".", StringComparison.Ordinal))
            .OrderByDescending(module => module.Namespace.Length).FirstOrDefault();
    }
}

// Package code runs inside the restricted C# profile. Reading files, the
// network and reflection open only with the permission the creator gave the
// package when adding it. Native code, unsafe code and process control never do.
internal static class PackageCodeProfile
{
    private static readonly string[] AlwaysDeniedNamespaces =
    [
        "System.Runtime.InteropServices", "System.Runtime.Loader",
        "SagaEngine.Scripting.RuntimeBridge", "Microsoft.Win32",
    ];

    private static readonly string[] AlwaysDeniedTypes =
    [
        "System.Diagnostics.Process", "System.Diagnostics.ProcessStartInfo", "System.AppDomain",
        "System.Environment", "System.Runtime.CompilerServices.Unsafe", "System.GC",
    ];

    private static readonly string[] EnvironmentAllowed = ["NewLine", "TickCount", "TickCount64", "ProcessorCount"];

    private static readonly (string Permission, string[] Namespaces, string[] Types)[] Gated =
    [
        ("files", ["System.IO.Pipes", "System.IO.MemoryMappedFiles", "System.IO.IsolatedStorage",
                   "System.IO.Compression"],
            ["System.IO.File", "System.IO.FileInfo", "System.IO.Directory", "System.IO.DirectoryInfo",
             "System.IO.FileStream", "System.IO.FileSystemInfo", "System.IO.FileSystemWatcher",
             "System.IO.DriveInfo", "System.IO.StreamReader", "System.IO.StreamWriter",
             "System.IO.RandomAccess"]),
        ("network", ["System.Net"], ["SagaEngine.Scripting.ScriptHttp", "SagaEngine.Scripting.ScriptHttpRequest",
            "SagaEngine.Scripting.ScriptHttpBuilder"]),
        ("reflection", ["System.Reflection"], ["System.Activator"]),
    ];

    private static readonly string[] ReflectiveTypeMembers =
    [
        "GetMethod", "GetMethods", "GetField", "GetFields", "GetProperty", "GetProperties",
        "GetMember", "GetMembers", "InvokeMember", "GetConstructor", "GetConstructors",
        "GetEvent", "GetEvents", "GetNestedType", "GetNestedTypes", "GetInterface",
        "GetRuntimeMethod", "GetRuntimeProperty", "GetTypeInfo",
    ];

    public static void Validate(PackageCodeSet code, CSharpCompilation compilation,
        List<WorkerDiagnostic> diagnostics)
    {
        foreach (var tree in compilation.SyntaxTrees.Where(tree => code.IsPackagePath(tree.FilePath)))
        {
            var file = code.Files.Single(item => item.DisplayPath == tree.FilePath);
            var module = code.Modules.Single(item =>
                item.PackageId == file.PackageId && item.Module == file.Module);
            var granted = code.Permissions.TryGetValue(file.PackageId, out var list)
                ? list : Array.Empty<string>();
            var model = compilation.GetSemanticModel(tree, ignoreAccessibility: false);
            var root = tree.GetCompilationUnitRoot();
            var reported = new HashSet<string>(StringComparer.Ordinal);
            void Deny(string id, SyntaxNode at, string message)
            {
                var line = at.GetLocation().GetLineSpan().StartLinePosition;
                if (!reported.Add($"{id}:{line.Line}:{message}")) return;
                diagnostics.Add(new WorkerDiagnostic
                {
                    Code = id, Path = tree.FilePath, Message = message,
                    Line = line.Line + 1, Column = line.Character + 1,
                });
            }

            if (root.Members.OfType<GlobalStatementSyntax>().Any())
                Deny("Script.PackageCode.TopLevelCode", root,
                    "Package code cannot run top-level statements. Put code inside a class.");
            foreach (var type in root.DescendantNodes().OfType<BaseTypeDeclarationSyntax>()
                         .Where(item => item.Parent is not BaseTypeDeclarationSyntax))
            {
                var declared = model.GetDeclaredSymbol(type)?.ContainingNamespace;
                var name = declared is null || declared.IsGlobalNamespace ? "" : declared.ToDisplayString();
                if (name != module.Namespace &&
                    !name.StartsWith(module.Namespace + ".", StringComparison.Ordinal))
                    Deny("Script.PackageCode.NamespaceOutside", type,
                        $"Types in module {module.Module} belong in namespace {module.Namespace}.");
            }
            foreach (var node in root.DescendantNodes())
            {
                switch (node)
                {
                    case UnsafeStatementSyntax or PointerTypeSyntax or FunctionPointerTypeSyntax:
                        Deny("Script.PackageCode.Unsafe", node, "Package code cannot use unsafe code or pointers.");
                        continue;
                    case MemberDeclarationSyntax member when member.Modifiers.Any(m =>
                            m.IsKind(SyntaxKind.UnsafeKeyword) || m.IsKind(SyntaxKind.ExternKeyword)):
                        Deny("Script.PackageCode.Native", member,
                            "Package code cannot declare unsafe or external (native) members.");
                        continue;
                    case AttributeSyntax attribute when (attribute.Name is QualifiedNameSyntax qualified
                            ? qualified.Right.Identifier.Text : attribute.Name.ToString()) is
                            "DllImport" or "DllImportAttribute" or "LibraryImport" or
                            "LibraryImportAttribute" or "UnmanagedCallersOnly" or
                            "UnmanagedCallersOnlyAttribute" or "ModuleInitializer" or
                            "ModuleInitializerAttribute":
                        Deny("Script.PackageCode.Native", attribute,
                            "Package code cannot load native code or run module initializers.");
                        continue;
                }
                // Judge each name once, as a whole: System.IO.File.ReadAllText
                // is one use of File, not uses of System, IO and File.
                if (node is not (IdentifierNameSyntax or GenericNameSyntax or
                        MemberAccessExpressionSyntax or MemberBindingExpressionSyntax or QualifiedNameSyntax or AliasQualifiedNameSyntax) ||
                    node.Parent is MemberAccessExpressionSyntax or QualifiedNameSyntax or
                        AliasQualifiedNameSyntax or MemberBindingExpressionSyntax ||
                    InDeclarationName(node))
                    continue;
                var symbol = model.GetSymbolInfo(node).Symbol;
                if (symbol is null) continue;
                var type = symbol as INamedTypeSymbol ?? symbol.ContainingType;
                var typeName = type?.OriginalDefinition.ToDisplayString(
                    SymbolDisplayFormat.FullyQualifiedFormat).Replace("global::", "") ?? "";
                var nsSymbol = symbol as INamespaceSymbol ?? type?.ContainingNamespace ?? symbol.ContainingNamespace;
                var ns = nsSymbol is null || nsSymbol.IsGlobalNamespace ? "" : nsSymbol.ToDisplayString();
                if (AlwaysDeniedNamespaces.Any(item => Within(ns, item)) ||
                    (AlwaysDeniedTypes.Contains(typeName, StringComparer.Ordinal) &&
                     !(typeName == "System.Environment" && EnvironmentAllowed.Contains(symbol.Name))))
                {
                    Deny("Script.PackageCode.Denied", node,
                        $"Package code cannot use {(typeName.Length > 0 ? typeName : ns)}.");
                    continue;
                }
                foreach (var (permission, namespaces, types) in Gated)
                {
                    if (granted.Contains(permission, StringComparer.Ordinal)) continue;
                    var reflective = permission == "reflection" && typeName == "System.Type" &&
                        (ReflectiveTypeMembers.Contains(symbol.Name, StringComparer.Ordinal) ||
                         (symbol.Name == "GetType" && symbol is IMethodSymbol { IsStatic: true }));
                    var http = permission == "network" && symbol is IPropertySymbol
                        { Type: { } propertyType } && propertyType.ToDisplayString() == "SagaEngine.Scripting.ScriptHttp";
                    var transfer = permission == "files" && symbol.Name is "Download" or "Upload" &&
                        typeName is "SagaEngine.Scripting.ScriptHttp" or "SagaEngine.Scripting.ScriptHttpBuilder";
                    if (reflective || http || transfer || namespaces.Any(item => Within(ns, item)) ||
                        types.Contains(typeName, StringComparer.Ordinal))
                        Deny("Script.PackageCode.PermissionRequired", node,
                            $"This package needs the {permission} permission to use {(typeName.Length > 0 ? typeName : ns)}. Add it to package.json, then allow it when you add the package.");
                }
                // A package depends only on Saga and .NET, never on another
                // project package, so each one can be added or removed alone.
                if (type is not null && code.OwnerOf(type.ContainingNamespace) is { } owner &&
                    owner.PackageId != file.PackageId &&
                    type.DeclaringSyntaxReferences.Any(item => code.IsPackagePath(item.SyntaxTree.FilePath)))
                    Deny("Script.PackageCode.OtherPackage", node,
                        $"Package code cannot use package {owner.PackageId}. Each package stands alone.");
                else if (type is not null && type.DeclaringSyntaxReferences.Any(item =>
                             !code.IsPackagePath(item.SyntaxTree.FilePath) &&
                             !item.SyntaxTree.FilePath.StartsWith("__", StringComparison.Ordinal)))
                    Deny("Script.PackageCode.ProjectCode", node,
                        $"Package code cannot use the project's own script {type.Name}. A package works in any project.");
            }
        }
    }

    // A using directive or the name of a namespace being declared is not a use.
    private static bool InDeclarationName(SyntaxNode node)
    {
        foreach (var ancestor in node.Ancestors())
        {
            if (ancestor is UsingDirectiveSyntax) return true;
            if (ancestor is BaseNamespaceDeclarationSyntax declaration &&
                declaration.Name.Span.Contains(node.Span)) return true;
        }
        return false;
    }

    private static bool Within(string ns, string root) =>
        ns == root || ns.StartsWith(root + ".", StringComparison.Ordinal);

    // Project scripts see a module's C# only while that module is in the project.
    public static void ValidateProjectUsage(PackageCodeSet code, CSharpCompilation compilation,
        List<WorkerDiagnostic> diagnostics)
    {
        if (code.IsEmpty) return;
        foreach (var tree in compilation.SyntaxTrees.Where(tree =>
                     !code.IsPackagePath(tree.FilePath) &&
                     !tree.FilePath.StartsWith("__", StringComparison.Ordinal)))
        {
            var model = compilation.GetSemanticModel(tree);
            var seen = new HashSet<string>(StringComparer.Ordinal);
            foreach (var node in tree.GetRoot().DescendantNodes())
            {
                if (node is not (IdentifierNameSyntax or GenericNameSyntax)) continue;
                if (node.Ancestors().OfType<UsingDirectiveSyntax>().Any()) continue;
                var symbol = model.GetSymbolInfo(node).Symbol;
                var type = symbol as INamedTypeSymbol ?? symbol?.ContainingType;
                if (type is null || !type.DeclaringSyntaxReferences.Any(item =>
                        code.IsPackagePath(item.SyntaxTree.FilePath))) continue;
                var owner = code.OwnerOf(type.ContainingNamespace);
                if (owner is null || owner.Enabled) continue;
                var line = node.GetLocation().GetLineSpan().StartLinePosition;
                if (!seen.Add($"{line.Line}:{owner.Module}")) continue;
                diagnostics.Add(new WorkerDiagnostic
                {
                    Code = "Script.PackageVisibility.DisabledModule", Path = tree.FilePath,
                    Message = $"Package-owned API '{type.Name}' at {line.Line + 1}:{line.Character + 1} requires disabled module '{owner.PackageId}/{owner.Module}'.",
                    Line = line.Line + 1, Column = line.Character + 1,
                });
            }
        }
    }
}
