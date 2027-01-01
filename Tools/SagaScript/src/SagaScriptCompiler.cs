// SPDX-License-Identifier: MPL-2.0
// SagaScriptCompiler.cs
// Emits validated SagaScript assemblies and script artifact manifests.

using System.Runtime.InteropServices;
using System.Text;
using System.Text.Json;
using Microsoft.CodeAnalysis;
using Microsoft.CodeAnalysis.CSharp;
using Microsoft.CodeAnalysis.Emit;
using Microsoft.CodeAnalysis.Text;

namespace SagaScript;

internal sealed record SagaScriptCompileRequest
{
    public required AnalysisResult Analysis { get; init; }
    public required IReadOnlyList<string> SourceFiles { get; init; }
    // Verified copies of project code package sources, with the path their
    // diagnostics should name (Packages/<id>/...).
    public IReadOnlyList<(string FullPath, string DisplayPath)> PackageSourceFiles { get; init; } = [];
    public required string ManifestOutputDirectory { get; init; }
    public required string ArtifactOutputDirectory { get; init; }
    public required string ProjectRoot { get; init; }
    public string AssemblyName { get; init; } = "SagaProjectScripts";
    public bool Development { get; init; }
    public string RuntimeBridgeAssemblyPath { get; init; } = "";
}

internal sealed record SagaScriptCompileResult
{
    public required ScriptArtifactManifest ScriptArtifactManifest { get; init; }
    public required GenericArtifactManifest GenericArtifactManifest { get; init; }
    public required DiagnosticReport DiagnosticReport { get; init; }
}

internal static class SagaScriptCompiler
{
    private const string AttributeShimPath = "__SagaScriptAttributes.g.cs";
    private const string RuntimeBridgeAssemblyName = "SagaScript.RuntimeBridge.dll";
    private const string RuntimeBridgeMissingCode = "Script.Toolchain.RuntimeBridgeMissing";

    public static SagaScriptCompileResult Compile(SagaScriptCompileRequest request)
    {
        if (string.IsNullOrWhiteSpace(request.AssemblyName) ||
            Path.GetFileName(request.AssemblyName) != request.AssemblyName)
            throw new ArgumentException("Assembly name must be a single file name.");
        using var publication = new CompilePublication(request);

        var diagnostics = request.Analysis.Diagnostics.ToList();
        if (!request.Analysis.Summary.HasBlockingDiagnostics)
        {
            EmitAssembly(request with { ArtifactOutputDirectory = publication.Artifacts }, diagnostics);
        }

        var summary = SagaScriptAnalyzer.BuildSummary(diagnostics);
        var analysis = request.Analysis with
        {
            Diagnostics = diagnostics,
            Summary = summary
        };

        var scriptArtifacts = ManifestWriter.BuildScriptArtifactManifest(
            analysis,
            request.ProjectRoot,
            publication.Artifacts,
            request.AssemblyName,
            request.ArtifactOutputDirectory);
        var genericArtifacts = ManifestWriter.BuildGenericScriptArtifactManifest(scriptArtifacts);
        var diagnosticsReport = ManifestWriter.BuildDiagnosticReport(analysis);

        ManifestWriter.WriteJson(
            Path.Combine(publication.Manifests, "script_bindings.json"),
            ManifestWriter.BuildBindingManifest(analysis));
        ManifestWriter.WriteJson(
            Path.Combine(publication.Manifests, "script_capabilities.json"),
            ManifestWriter.BuildCapabilityManifest(analysis));
        ManifestWriter.WriteJson(
            Path.Combine(publication.Manifests, "script_artifacts.json"),
            scriptArtifacts);
        ManifestWriter.WriteJson(
            Path.Combine(publication.Manifests, "artifact_manifest.scripts.json"),
            genericArtifacts);
        ManifestWriter.WriteJson(
            Path.Combine(publication.Manifests, "sagascript_diagnostics.json"),
            diagnosticsReport);
        publication.Commit(!summary.HasBlockingDiagnostics);

        return new SagaScriptCompileResult
        {
            ScriptArtifactManifest = scriptArtifacts,
            GenericArtifactManifest = genericArtifacts,
            DiagnosticReport = diagnosticsReport
        };
    }

    private static void EmitAssembly(SagaScriptCompileRequest request, List<SagaDiagnostic> diagnostics)
    {
        var runtimeBridgeAssembly = ResolveRuntimeBridgeAssembly(request.RuntimeBridgeAssemblyPath);
        if (runtimeBridgeAssembly is null)
        {
            diagnostics.Add(new SagaDiagnostic
            {
                Severity = SagaDiagnosticSeverity.Error.ToString(),
                Code = RuntimeBridgeMissingCode,
                Message = "SagaScript compile requires SagaScript.RuntimeBridge.dll. Build the managed runtime bridge or set SAGASCRIPT_RUNTIME_BRIDGE_ASSEMBLY."
            });
            return;
        }

        var syntaxTrees = request.SourceFiles
            .Order(StringComparer.Ordinal)
            .Select(file => CSharpSyntaxTree.ParseText(
                SourceText.From(File.ReadAllText(file), Encoding.UTF8),
                new CSharpParseOptions(LanguageVersion.Latest),
                path: SyntaxPath(request.ProjectRoot, file)))
            .Concat(request.PackageSourceFiles
                .OrderBy(file => file.DisplayPath, StringComparer.Ordinal)
                .Select(file => CSharpSyntaxTree.ParseText(
                    SourceText.From(File.ReadAllText(file.FullPath), Encoding.UTF8),
                    new CSharpParseOptions(LanguageVersion.Latest),
                    path: file.DisplayPath)))
            .Append(AttributeShimTree())
            .ToArray();

        var assemblyPath = Path.Combine(request.ArtifactOutputDirectory, request.AssemblyName + ".scripts.dll");
        var symbolsPath = Path.Combine(request.ArtifactOutputDirectory, request.AssemblyName + ".scripts.pdb");
        var runtimeConfigPath = Path.Combine(request.ArtifactOutputDirectory, request.AssemblyName + ".scripts.runtimeconfig.json");

        var compilation = CSharpCompilation.Create(
            request.AssemblyName + ".Scripts",
            syntaxTrees,
            BuildMetadataReferences(runtimeBridgeAssembly),
            new CSharpCompilationOptions(
                OutputKind.DynamicallyLinkedLibrary,
                optimizationLevel: request.Development ? OptimizationLevel.Debug : OptimizationLevel.Release,
                deterministic: true,
                concurrentBuild: false,
                nullableContextOptions: NullableContextOptions.Enable));

        using var assemblyStream = File.Create(assemblyPath);
        using var symbolsStream = File.Create(symbolsPath);
        var emit = compilation.Emit(
            assemblyStream,
            pdbStream: symbolsStream,
            options: new EmitOptions(debugInformationFormat: DebugInformationFormat.PortablePdb,
                pdbFilePath: request.Development ? Path.GetFileName(symbolsPath) : null));
        if (!emit.Success)
        {
            assemblyStream.Close();
            symbolsStream.Close();
            TryDelete(assemblyPath);
            TryDelete(symbolsPath);
            TryDelete(runtimeConfigPath);
            diagnostics.AddRange(emit.Diagnostics
                .Where(diagnostic => diagnostic.Severity is DiagnosticSeverity.Error)
                .Select(ToSagaDiagnostic));
            return;
        }

        WriteRuntimeConfig(runtimeConfigPath);
        File.Copy(
            runtimeBridgeAssembly,
            Path.Combine(request.ArtifactOutputDirectory, RuntimeBridgeAssemblyName),
            overwrite: true);
    }

    private static IReadOnlyList<MetadataReference> BuildMetadataReferences(
        string runtimeBridgeAssembly)
    {
        var trustedPlatformAssemblies =
            AppContext.GetData("TRUSTED_PLATFORM_ASSEMBLIES") as string;
        if (!string.IsNullOrWhiteSpace(trustedPlatformAssemblies))
        {
            return trustedPlatformAssemblies
                .Split(Path.PathSeparator)
                .Where(path => path.EndsWith(".dll", StringComparison.OrdinalIgnoreCase))
                .Append(runtimeBridgeAssembly)
                .Distinct(StringComparer.Ordinal)
                .Order(StringComparer.Ordinal)
                .Select(path => MetadataReference.CreateFromFile(path))
                .ToArray();
        }

        return new[]
        {
            MetadataReference.CreateFromFile(typeof(object).Assembly.Location),
            MetadataReference.CreateFromFile(typeof(Attribute).Assembly.Location),
            MetadataReference.CreateFromFile(typeof(Enumerable).Assembly.Location),
            MetadataReference.CreateFromFile(typeof(RuntimeInformation).Assembly.Location),
            MetadataReference.CreateFromFile(runtimeBridgeAssembly)
        };
    }

    private static string? ResolveRuntimeBridgeAssembly(string preferredPath)
    {
        if (!string.IsNullOrWhiteSpace(preferredPath))
        {
            var trusted = Path.GetFullPath(preferredPath);
            return File.Exists(trusted) ? trusted : null;
        }
        var candidates = new List<string>();
        var environmentPath = Environment.GetEnvironmentVariable("SAGASCRIPT_RUNTIME_BRIDGE_ASSEMBLY");
        if (!string.IsNullOrWhiteSpace(environmentPath))
        {
            candidates.Add(environmentPath);
        }

        candidates.Add(Path.Combine(AppContext.BaseDirectory, RuntimeBridgeAssemblyName));

        return candidates
            .Select(Path.GetFullPath)
            .FirstOrDefault(File.Exists);
    }

    private static string SyntaxPath(string projectRoot, string sourceFile)
    {
        if (string.IsNullOrWhiteSpace(projectRoot))
        {
            return Path.GetFileName(sourceFile);
        }
        var relative = Path.GetRelativePath(Path.GetFullPath(projectRoot), Path.GetFullPath(sourceFile))
            .Replace(Path.DirectorySeparatorChar, '/');
        return relative.StartsWith("../", StringComparison.Ordinal) ? Path.GetFileName(sourceFile) : relative;
    }

    private static SagaDiagnostic ToSagaDiagnostic(Diagnostic diagnostic)
    {
        var span = diagnostic.Location.GetLineSpan();
        SourceRange? range = diagnostic.Location.IsInSource
            ? new SourceRange(
                span.StartLinePosition.Line + 1,
                span.StartLinePosition.Character + 1,
                span.EndLinePosition.Line + 1,
                span.EndLinePosition.Character + 1)
            : null;

        return new SagaDiagnostic
        {
            Severity = SagaDiagnosticSeverity.Error.ToString(),
            Code = "Script.Compile.Roslyn",
            // English and without the "file(line,col): error" prefix: the
            // place travels in SourceFile and SourceRange.
            Message = $"{diagnostic.GetMessage(System.Globalization.CultureInfo.InvariantCulture)} ({diagnostic.Id})",
            SourceFile = diagnostic.Location.IsInSource ? span.Path : null,
            SourceRange = range
        };
    }

    private static void WriteRuntimeConfig(string runtimeConfigPath)
    {
        var payload = new
        {
            runtimeOptions = new
            {
                tfm = ToolInfo.TargetFramework,
                framework = new
                {
                    name = "Microsoft.NETCore.App",
                    version = ToolInfo.RuntimeFrameworkVersion
                },
                // Gameplay runs with invariant globalization: results do not
                // depend on host culture data, and the pinned private runtime
                // needs no machine-global ICU installation.
                configProperties = new Dictionary<string, object>
                {
                    ["System.Globalization.Invariant"] = true,
                }
            }
        };

        var json = JsonSerializer.Serialize(payload, new JsonSerializerOptions
        {
            PropertyNamingPolicy = JsonNamingPolicy.CamelCase,
            WriteIndented = true
        });
        File.WriteAllText(runtimeConfigPath, json + Environment.NewLine);
    }

    internal static SyntaxTree AttributeShimTree() => CSharpSyntaxTree.ParseText(
        SourceText.From(BuildAttributeShim(), Encoding.UTF8), path: AttributeShimPath);

    private static string BuildAttributeShim()
    {
        return """
global using System;

[AttributeUsage(AttributeTargets.Class | AttributeTargets.Method, AllowMultiple = false)]
internal sealed class SagaScriptIdAttribute : Attribute
{
    public SagaScriptIdAttribute(string value) {}
}

[AttributeUsage(AttributeTargets.Method, AllowMultiple = false)]
internal sealed class BlockCallableAttribute : Attribute {}

[AttributeUsage(AttributeTargets.Method, AllowMultiple = false)]
internal sealed class BlockCategoryAttribute : Attribute
{
    public BlockCategoryAttribute(string value) {}
}

[AttributeUsage(AttributeTargets.Method, AllowMultiple = false)]
internal sealed class BlockNameAttribute : Attribute
{
    public BlockNameAttribute(string value) {}
}

[AttributeUsage(AttributeTargets.Method, AllowMultiple = false)]
internal sealed class ClientOnlyAttribute : Attribute {}

[AttributeUsage(AttributeTargets.Method, AllowMultiple = false)]
internal sealed class ServerOnlyAttribute : Attribute {}

[AttributeUsage(AttributeTargets.Method, AllowMultiple = false)]
internal sealed class SharedPureAttribute : Attribute {}

[AttributeUsage(AttributeTargets.Method, AllowMultiple = false)]
internal sealed class WritesPersistentStateAttribute : Attribute {}

[AttributeUsage(AttributeTargets.Method, AllowMultiple = false)]
internal sealed class ReplicatesAttribute : Attribute {}

[AttributeUsage(AttributeTargets.Method, AllowMultiple = false)]
internal sealed class PredictionUnsafeAttribute : Attribute {}

[AttributeUsage(AttributeTargets.Method, AllowMultiple = true)]
internal sealed class RequiresCapabilityAttribute : Attribute
{
    public RequiresCapabilityAttribute(string value) {}
}

[AttributeUsage(AttributeTargets.Method, AllowMultiple = false)]
internal sealed class GeneratedCodeOriginAttribute : Attribute
{
    public GeneratedCodeOriginAttribute(string sourceResourceId, string sourceHash, string generatedPath) {}
}

namespace Saga
{
    public enum SagaApiLevel
    {
        High,
        Low
    }

    public enum SagaApiDomain
    {
        Gameplay,
        Runtime,
        Server,
        Networking,
        UI,
        Diagnostics,
        Assets,
        Packaging
    }

    [AttributeUsage(AttributeTargets.Class | AttributeTargets.Method, AllowMultiple = false)]
    public sealed class SagaBehaviorAttribute : Attribute
    {
        public SagaApiLevel Level { get; set; }
        public SagaApiDomain Domain { get; set; }
        public string Id { get; set; } = "";
    }

    [AttributeUsage(AttributeTargets.Method, AllowMultiple = false)]
    public sealed class SagaNodeAttribute : Attribute
    {
        public SagaApiLevel Level { get; set; }
        public SagaApiDomain Domain { get; set; }
        public string Id { get; set; } = "";
        public string DisplayName { get; set; } = "";
        public string Capability { get; set; } = "";
    }

    [AttributeUsage(AttributeTargets.Class, AllowMultiple = false)]
    public sealed class SagaLibraryAttribute : Attribute
    {
        public SagaApiLevel Level { get; set; }
        public SagaApiDomain Domain { get; set; }
        public string Id { get; set; } = "";
    }
}

namespace Saga.Gameplay.HighLevel
{
    public sealed class Player {}
    public sealed class Door
    {
        public static void Open(Door door) {}
    }
    public static class Inventory
    {
        public static bool Has(Player player, string itemId) => false;
    }
    public static class Quest
    {
        public static void Complete(Player player, string questId) {}
    }
}

namespace Saga.Gameplay.LowLevel
{
    public readonly struct EntityId
    {
        public EntityId(long value) { Value = value; }
        public long Value { get; }
    }

    public readonly struct InventorySlot
    {
        public InventorySlot(int value) { Value = value; }
        public int Value { get; }
    }

    public static class GameplayOps
    {
        public static bool QueryInventorySlot(InventorySlot slot, string itemId) => false;
        public static void SetDoorState(EntityId door, string state) {}
        public static void ApplyItemDelta(InventorySlot slot, string itemId, int delta) {}
        public static void EmitGameplayEvent(string eventId) {}
    }
}

namespace Saga.Server.LowLevel
{
    public static class ServerOps
    {
        public static bool ValidateAuthority(long entityId) => true;
        public static void ApplyServerMutation(string mutationId) {}
        public static void MarkDirty(long entityId) {}
    }
}

namespace Saga.Diagnostics.LowLevel
{
    public static class DiagnosticsOps
    {
        public static void EmitDiagnostic(string code, string message) {}
    }
}
""";
    }

    private static void TryDelete(string path)
    {
        try
        {
            if (File.Exists(path))
            {
                File.Delete(path);
            }
        }
        catch (IOException)
        {
        }
    }
}
