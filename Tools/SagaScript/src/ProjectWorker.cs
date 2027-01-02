// SPDX-License-Identifier: MPL-2.0

using System.Globalization;
using System.Text;
using System.Text.Json;
using Microsoft.CodeAnalysis;
using Microsoft.CodeAnalysis.CSharp;
using Microsoft.CodeAnalysis.CSharp.Syntax;
using Microsoft.CodeAnalysis.Operations;
using SagaProjectKit.Core;

namespace SagaScript;

internal static class ProjectWorker
{
    private static readonly string[] SupportedOperations = ["analyze", "compile", "project-blocks"];

    public static int Run(string requestPath, string resultPath, string progressPath)
    {
        ProjectWorkerRequest request = new();
        ProjectSourceSelection? selection = null;
        var diagnostics = new List<WorkerDiagnostic>();
        string sourceSetHash = "";
        string staging = "";
        try
        {
            InitializeProgress(progressPath);
            request = ReadRequest(requestPath, diagnostics);
            Progress(progressPath, request, "ValidatingRequest");
            if (diagnostics.Count > 0)
            {
                return Finish(resultPath, Failure(request, "InvalidRequest", diagnostics));
            }
            if (Cancelled(request))
            {
                return Finish(resultPath, Failure(request, "Cancellation", [], cancelled: true));
            }

            selection = LoadProject(request, diagnostics);
            Progress(progressPath, request, "ValidatingProject");
            if (diagnostics.Count > 0 || selection is null)
            {
                return Finish(resultPath, Failure(request, "ProjectValidation", diagnostics));
            }
            if (Cancelled(request))
            {
                return Finish(resultPath, Failure(request, "Cancellation", [], cancelled: true));
            }

            var canonicalSources = CanonicalSources(selection);
            sourceSetHash = CanonicalJson.Hash(CanonicalJson.Serialize(canonicalSources));
            ValidateSelectedSources(request, canonicalSources, diagnostics);
            ValidateVerifiedInputs(request, selection, diagnostics);
            var allowedApis = LoadAllowedApiSurface(request, diagnostics);
            var runtimeBridgeAssembly = ResolveWorkerRuntimeBridgeAssembly(request, diagnostics);
            var packageCode = PackageCodeSet.Load(request, diagnostics);
            Progress(progressPath, request, "VerifyingInputs");
            if (diagnostics.Count > 0)
            {
                return Finish(resultPath, Failure(request, "DependencyValidation", diagnostics, sourceSetHash));
            }
            if (Cancelled(request))
            {
                return Finish(resultPath, Failure(request, "Cancellation", [], sourceSetHash, cancelled: true));
            }

            var behaviors = AnalyzeBehaviors(selection, canonicalSources, runtimeBridgeAssembly,
                packageCode, diagnostics);
            PackageVisibilityValidator.Validate(selection, runtimeBridgeAssembly,
                request.OwnershipCatalog, packageCode, diagnostics);
            ValidateSceneBindings(selection, behaviors, diagnostics);
            Progress(progressPath, request, "Analyzing");
            if (diagnostics.Count > 0)
            {
                return Finish(resultPath, Failure(request, "Analysis", diagnostics, sourceSetHash));
            }
            if (Cancelled(request))
            {
                return Finish(resultPath, Failure(request, "Cancellation", [], sourceSetHash, cancelled: true));
            }
            staging = WorkerFileSupport.BuildStagingPath(request.OutputRoot, request.OperationId);
            if (Directory.Exists(staging))
            {
                Directory.Delete(staging, recursive: true);
            }
            Directory.CreateDirectory(staging);
            var compileResult = Compile(selection, staging, runtimeBridgeAssembly, packageCode,
                request.Development);
            foreach (var item in compileResult.DiagnosticReport.Diagnostics.Where(SagaScriptAnalyzer.IsBlocking))
            {
                diagnostics.Add(new WorkerDiagnostic
                {
                    Code = item.Code,
                    Path = RelativeSource(selection.ProjectRoot, item.SourceFile ?? ""),
                    Message = item.Message,
                    Severity = item.Severity,
                    Line = item.SourceRange?.StartLine ?? 0,
                    Column = item.SourceRange?.StartColumn ?? 0,
                });
            }
            Progress(progressPath, request, "Compiling");
            if (diagnostics.Count > 0)
            {
                return Finish(resultPath, Failure(request, "Compilation", diagnostics, sourceSetHash));
            }
            if (Cancelled(request))
            {
                return Finish(resultPath, Failure(request, "Cancellation", [], sourceSetHash, cancelled: true));
            }

            var artifacts = ProjectWorkerArtifactBuilder.Build(request, canonicalSources, sourceSetHash,
                behaviors, allowedApis, staging, runtimeBridgeAssembly, diagnostics);
            Progress(progressPath, request, "Projecting");
            if (diagnostics.Count > 0)
            {
                return Finish(resultPath, Failure(request, "Analysis", diagnostics, sourceSetHash));
            }
            if (Cancelled(request))
            {
                return Finish(resultPath, Failure(request, "Cancellation", [], sourceSetHash, cancelled: true));
            }

            Progress(progressPath, request, "FreshnessCheck");
            if (!IsFresh(request, selection, canonicalSources))
            {
                diagnostics.Add(Error("Script.Worker.StaleResult", "",
                    "Project, source, lock, reference, or surface input changed before publication."));
                return Finish(resultPath, Failure(request, "StaleResult", diagnostics, sourceSetHash, stale: true));
            }
            if (Cancelled(request))
            {
                return Finish(resultPath, Failure(request, "Cancellation", [], sourceSetHash, cancelled: true));
            }

            (string ManifestHash, IReadOnlyList<PublishedWorkerArtifact> Artifacts) publication;
            try
            {
                publication = Publish(request, selection, canonicalSources, sourceSetHash, artifacts);
            }
            catch (OperationCanceledException)
            {
                return Finish(resultPath, Failure(request, "Cancellation", [], sourceSetHash, cancelled: true));
            }
            catch (StaleWorkerResultException exception)
            {
                diagnostics.Add(Error("Script.Worker.StaleResult", "publication", exception.Message));
                return Finish(resultPath, Failure(request, "StaleResult", diagnostics, sourceSetHash, stale: true));
            }
            catch (Exception exception)
            {
                diagnostics.Add(Error("Script.Worker.PublishFailed", "outputRoot", exception.Message));
                return Finish(resultPath, Failure(request, "Publication", diagnostics, sourceSetHash));
            }
            Progress(progressPath, request, "Publishing");
            Progress(progressPath, request, "Completed");
            return Finish(resultPath, new ProjectWorkerResult
            {
                OperationId = request.OperationId,
                SourceRevision = request.SourceRevision,
                Status = "Passed",
                ProjectId = request.Project.ProjectId,
                ProjectHash = request.Project.Hash,
                SourceSetHash = sourceSetHash,
                PackageLockHash = request.PackageLock.Hash,
                PackageGenerationId = request.PackageGenerationId,
                PackageGenerationHash = request.PackageGenerationHash,
                PackageGenerationManifestHash = request.PackageGenerationManifestHash,
                PackageGraphHash = request.PackageGraphHash,
                ReferenceManifestHash = request.ReferenceManifest.Hash,
                ApiSurfaceManifestHash = request.ApiSurfaceManifest.Hash,
                OwnershipCatalogHash = request.OwnershipCatalog.Hash,
                RuntimeBridgeAssemblyHash = request.RuntimeBridge.AssemblyHash,
                CurrentManifestPath = "manifests/current.json",
                CurrentManifestHash = publication.ManifestHash,
                Artifacts = publication.Artifacts,
            });
        }
        catch (Exception exception)
        {
            diagnostics.Add(Error("Script.Worker.InternalFailure", "", exception.Message));
            return Finish(resultPath, Failure(request, "Internal", diagnostics, sourceSetHash));
        }
        finally
        {
            if (staging.Length > 0 && Directory.Exists(staging))
            {
                Directory.Delete(staging, recursive: true);
            }
        }
    }

    private static ProjectWorkerRequest ReadRequest(string path, List<WorkerDiagnostic> diagnostics)
    {
        if (!File.Exists(path))
        {
            diagnostics.Add(Error("Script.Worker.RequestMissing", path, "Worker request file is missing."));
            return new ProjectWorkerRequest();
        }
        try
        {
            using var document = JsonDocument.Parse(File.ReadAllBytes(path));
            ValidateObject(document.RootElement, "request",
                ["schemaVersion", "operationId", "project", "sourceRevision", "sources", "packageLock",
                    "packageGenerationId", "packageGenerationHash", "packageGenerationManifestHash", "packageGraphHash",
                    "referenceManifest", "apiSurfaceManifest", "ownershipCatalog", "runtimeBridge", "operations",
                    "outputRoot", "cancellation", "development"], diagnostics);
            if (document.RootElement.ValueKind == JsonValueKind.Object)
            {
                if (document.RootElement.TryGetProperty("project", out var project))
                    ValidateObject(project, "project", ["projectId", "path", "hash"], diagnostics);
                if (document.RootElement.TryGetProperty("sources", out var sources) && sources.ValueKind == JsonValueKind.Array)
                    foreach (var source in sources.EnumerateArray()) ValidateObject(source, "sources", ["path", "hash"], diagnostics);
                foreach (var name in new[] { "packageLock", "referenceManifest", "apiSurfaceManifest", "ownershipCatalog" })
                    if (document.RootElement.TryGetProperty(name, out var input))
                        ValidateObject(input, name, ["path", "hash"], diagnostics);
                if (document.RootElement.TryGetProperty("runtimeBridge", out var runtimeBridge))
                    ValidateObject(runtimeBridge, "runtimeBridge",
                        ["logicalReferenceId", "descriptorPath", "descriptorHash", "assemblyPath", "assemblyHash",
                         "targetFramework", "runtimeCompatibility", "trust"], diagnostics);
                if (document.RootElement.TryGetProperty("cancellation", out var cancellation))
                    ValidateObject(cancellation, "cancellation", ["operationId", "path"], diagnostics);
            }
            var request = JsonSerializer.Deserialize<ProjectWorkerRequest>(
                File.ReadAllBytes(path), CanonicalJson.SerializerOptions) ?? new ProjectWorkerRequest();
            if (request.SchemaVersion != 1)
                diagnostics.Add(Error("Script.Worker.SchemaUnsupported", "schemaVersion", "Worker request schemaVersion must be 1."));
            Require(request.OperationId, "operationId", diagnostics);
            Require(request.SourceRevision, "sourceRevision", diagnostics);
            Require(request.Project.ProjectId, "project.projectId", diagnostics);
            Require(request.Project.Path, "project.path", diagnostics);
            RequireHash(request.Project.Hash, "project.hash", diagnostics);
            RequireInput(request.PackageLock, "packageLock", diagnostics);
            Require(request.PackageGenerationId, "packageGenerationId", diagnostics);
            RequireHash(request.PackageGenerationHash, "packageGenerationHash", diagnostics);
            RequireHash(request.PackageGenerationManifestHash, "packageGenerationManifestHash", diagnostics);
            RequireHash(request.PackageGraphHash, "packageGraphHash", diagnostics);
            RequireInput(request.ReferenceManifest, "referenceManifest", diagnostics);
            RequireInput(request.ApiSurfaceManifest, "apiSurfaceManifest", diagnostics);
            RequireInput(request.OwnershipCatalog, "ownershipCatalog", diagnostics);
            Require(request.RuntimeBridge.LogicalReferenceId, "runtimeBridge.logicalReferenceId", diagnostics);
            Require(request.RuntimeBridge.DescriptorPath, "runtimeBridge.descriptorPath", diagnostics);
            RequireHash(request.RuntimeBridge.DescriptorHash, "runtimeBridge.descriptorHash", diagnostics);
            Require(request.RuntimeBridge.AssemblyPath, "runtimeBridge.assemblyPath", diagnostics);
            RequireHash(request.RuntimeBridge.AssemblyHash, "runtimeBridge.assemblyHash", diagnostics);
            Require(request.RuntimeBridge.TargetFramework, "runtimeBridge.targetFramework", diagnostics);
            Require(request.RuntimeBridge.RuntimeCompatibility, "runtimeBridge.runtimeCompatibility", diagnostics);
            Require(request.RuntimeBridge.Trust, "runtimeBridge.trust", diagnostics);
            Require(request.OutputRoot, "outputRoot", diagnostics);
            Require(request.Cancellation.OperationId, "cancellation.operationId", diagnostics);
            Require(request.Cancellation.Path, "cancellation.path", diagnostics);
            if (request.Cancellation.OperationId != request.OperationId)
                diagnostics.Add(Error("Script.Worker.CancellationIdentityMismatch", "cancellation.operationId", "Cancellation identity must match operationId."));
            var operations = request.Operations.Order(StringComparer.Ordinal).ToArray();
            if (!operations.SequenceEqual(SupportedOperations, StringComparer.Ordinal))
                diagnostics.Add(Error("Script.Worker.OperationSetInvalid", "operations", "Worker operation set must contain analyze, compile, and project-blocks exactly once."));
            return request;
        }
        catch (JsonException exception)
        {
            diagnostics.Add(Error("Script.Worker.RequestParseFailed", path, exception.Message));
            return new ProjectWorkerRequest();
        }
    }

    private static ProjectSourceSelection? LoadProject(ProjectWorkerRequest request,
        List<WorkerDiagnostic> diagnostics)
    {
        try
        {
            var selection = ProjectSourceSelection.Load(request.Project.Path);
            if (selection.Project.Manifest?.ProjectId != request.Project.ProjectId)
                diagnostics.Add(Error("Script.Worker.ProjectIdentityMismatch", "project.projectId", "Request projectId does not match the selected project."));
            if (selection.Project.ProjectHash != request.Project.Hash)
                diagnostics.Add(Error("Script.Worker.ProjectHashMismatch", "project.hash", "Request project hash is stale."));
            return selection;
        }
        catch (Exception exception)
        {
            diagnostics.Add(Error("Script.Worker.ProjectInvalid", request.Project.Path, exception.Message));
            return null;
        }
    }

    private static WorkerSourceInput[] CanonicalSources(ProjectSourceSelection selection) =>
        selection.SourceFiles.Select(path => new WorkerSourceInput
        {
            Path = RelativeSource(selection.ProjectRoot, path),
            Hash = CanonicalJson.HashFile(path),
        }).OrderBy(item => item.Path, StringComparer.Ordinal).ToArray();

    private static void ValidateSelectedSources(ProjectWorkerRequest request,
        IReadOnlyList<WorkerSourceInput> actual, List<WorkerDiagnostic> diagnostics)
    {
        var selected = request.Sources.OrderBy(item => item.Path, StringComparer.Ordinal).ToArray();
        if (selected.Select(item => item.Path).Distinct(StringComparer.Ordinal).Count() != selected.Length ||
            !CanonicalJson.Serialize(selected).SequenceEqual(CanonicalJson.Serialize(actual)))
        {
            diagnostics.Add(Error("Script.Worker.SourceSetMismatch", "sources",
                "Selected source paths and hashes must exactly match the canonical project source set."));
        }
    }

    private static void ValidateVerifiedInputs(ProjectWorkerRequest request,
        ProjectSourceSelection selection, List<WorkerDiagnostic> diagnostics)
    {
        foreach (var (name, input) in new[]
        {
            ("packageLock", request.PackageLock),
            ("referenceManifest", request.ReferenceManifest),
            ("apiSurfaceManifest", request.ApiSurfaceManifest),
            ("ownershipCatalog", request.OwnershipCatalog),
        })
        {
            if (!File.Exists(input.Path))
            {
                diagnostics.Add(Error("Script.Worker.VerifiedInputMissing", name, "Verified input file is missing."));
            }
            else if (CanonicalJson.HashFile(input.Path) != input.Hash)
            {
                diagnostics.Add(Error("Script.Worker.VerifiedInputHashMismatch", name, "Verified input hash does not match current bytes."));
            }
        }
        if (diagnostics.Count > 0) return;
        try
        {
            using var lockDocument = JsonDocument.Parse(File.ReadAllBytes(request.PackageLock.Path));
            var root = lockDocument.RootElement;
            if (root.GetProperty("schemaVersion").GetInt32() != PackageCompatibility.LockSchemaVersion ||
                root.GetProperty("engineVersion").GetString() != PackageCompatibility.RuntimeVersion ||
                root.GetProperty("projectId").GetString() != request.Project.ProjectId ||
                root.GetProperty("projectHash").GetString() != request.Project.Hash)
            {
                diagnostics.Add(Error("Script.Worker.LockProjectMismatch", "packageLock",
                    "Verified package lock does not match the selected project."));
            }
            var graphHash = root.GetProperty("graphHash").GetString();
            if (graphHash != request.PackageGraphHash)
                diagnostics.Add(Error("Script.Worker.PackageGraphMismatch", "packageGraphHash",
                    "Request package graph identity does not match the verified lock."));
            var distributionRoot = ResolveDistributionRoot(
                request.RuntimeBridge.DescriptorPath);
            foreach (var package in root.GetProperty("packages").EnumerateArray())
            {
                var trust = package.GetProperty("trust").GetString() ?? "";
                foreach (var artifact in package.GetProperty("artifacts").EnumerateArray())
                {
                    var kind = artifact.GetProperty("kind").GetString() ?? "";
                    var relative = artifact.GetProperty("distributionPath").GetString() ?? "";
                    var expectedHash = artifact.GetProperty("artifactHash").GetString() ?? "";
                    var full = Path.GetFullPath(Path.Combine(distributionRoot, relative));
                    var prefix = distributionRoot.TrimEnd(Path.DirectorySeparatorChar) + Path.DirectorySeparatorChar;
                    if (!full.StartsWith(prefix, StringComparison.Ordinal) || !File.Exists(full) ||
                        CanonicalJson.HashFile(full) != expectedHash)
                    {
                        diagnostics.Add(Error("Script.Worker.LockedArtifactInvalid", relative,
                            "Locked artifact is missing, outside the engine distribution, or hash-mismatched."));
                    }
                    if (kind is "managedReference" or "analyzer" && trust != "TrustedEngineDistribution")
                    {
                        diagnostics.Add(Error("Script.Worker.ExecutableTrustRejected", relative,
                            "Executable references and analyzers require TrustedEngineDistribution."));
                    }
                }
            }
            foreach (var (name, input) in new[]
            {
                ("referenceManifest", request.ReferenceManifest),
                ("apiSurfaceManifest", request.ApiSurfaceManifest),
                ("ownershipCatalog", request.OwnershipCatalog),
            })
            {
                using var document = JsonDocument.Parse(File.ReadAllBytes(input.Path));
                var metadata = document.RootElement;
                if (metadata.GetProperty("schemaVersion").GetInt32() != 1 ||
                    metadata.GetProperty("projectId").GetString() != request.Project.ProjectId ||
                    metadata.GetProperty("projectHash").GetString() != request.Project.Hash ||
                    metadata.GetProperty("graphHash").GetString() != graphHash)
                {
                    diagnostics.Add(Error("Script.Worker.GeneratedMetadataMismatch", name,
                        "Generated package metadata is not from the verified project graph."));
                }
            }
        }
        catch (Exception exception) when (exception is JsonException or InvalidOperationException or KeyNotFoundException)
        {
            diagnostics.Add(Error("Script.Worker.VerifiedInputInvalid", "packageGraph", exception.Message));
        }
    }

    private static IReadOnlyList<object> LoadAllowedApiSurface(ProjectWorkerRequest request,
        List<WorkerDiagnostic> diagnostics) =>
        ApiSurfaceAggregation.Load(request,
            ResolveDistributionRoot(request.RuntimeBridge.DescriptorPath), diagnostics);

    private static string ResolveWorkerRuntimeBridgeAssembly(ProjectWorkerRequest request,
        List<WorkerDiagnostic> diagnostics)
    {
        try
        {
            var bridge = request.RuntimeBridge;
            if (bridge.Trust != "TrustedEngineDistribution" || bridge.TargetFramework != ToolInfo.TargetFramework ||
                bridge.RuntimeCompatibility != PackageCompatibility.RuntimeVersion)
                throw new InvalidOperationException("Runtime bridge trust/framework/runtime compatibility is invalid.");
            if (!File.Exists(bridge.DescriptorPath) || CanonicalJson.HashFile(bridge.DescriptorPath) != bridge.DescriptorHash)
                throw new InvalidOperationException("Runtime bridge descriptor is missing or hash-mismatched.");
            if (!File.Exists(bridge.AssemblyPath) || CanonicalJson.HashFile(bridge.AssemblyPath) != bridge.AssemblyHash)
                throw new InvalidOperationException("Runtime bridge assembly is missing or hash-mismatched.");
            using var references = JsonDocument.Parse(File.ReadAllBytes(request.ReferenceManifest.Path));
            var reference = references.RootElement.GetProperty("references").EnumerateArray()
                .Single(item => item.GetProperty("artifactId").GetString() == bridge.LogicalReferenceId);
            if (reference.GetProperty("artifactHash").GetString() != bridge.DescriptorHash ||
                reference.GetProperty("resolvedAssemblyHash").GetString() != bridge.AssemblyHash ||
                reference.GetProperty("resolvedAssemblyLogicalPath").GetString() is null)
                throw new InvalidOperationException("Runtime bridge request does not match the verified reference manifest.");
            return bridge.AssemblyPath;
        }
        catch (Exception exception) when (exception is JsonException or InvalidOperationException or KeyNotFoundException)
        {
            diagnostics.Add(Error("Script.Worker.ManagedReferenceInvalid", "referenceManifest", exception.Message));
            return "";
        }
    }

    private static IReadOnlyList<WorkerBehavior> AnalyzeBehaviors(ProjectSourceSelection selection,
        IReadOnlyList<WorkerSourceInput> sources, string runtimeBridgeAssembly,
        PackageCodeSet packageCode, List<WorkerDiagnostic> diagnostics)
    {
        var sourceHashes = sources.ToDictionary(item => item.Path, item => item.Hash, StringComparer.Ordinal);
        var behaviors = new List<WorkerBehavior>();
        var sourceData = selection.SourceFiles.Order(StringComparer.Ordinal).Select(sourceFile =>
        {
            var relative = RelativeSource(selection.ProjectRoot, sourceFile);
            var text = File.ReadAllText(sourceFile, Encoding.UTF8);
            var tree = CSharpSyntaxTree.ParseText(text, new CSharpParseOptions(LanguageVersion.Latest), relative);
            return (sourceFile, relative, text, tree);
        }).ToArray();
        var trustedAssemblies = (AppContext.GetData("TRUSTED_PLATFORM_ASSEMBLIES") as string ?? "")
            .Split(Path.PathSeparator, StringSplitOptions.RemoveEmptyEntries)
            .Select(path => MetadataReference.CreateFromFile(path)).Cast<MetadataReference>().ToList();
        trustedAssemblies.Add(MetadataReference.CreateFromFile(runtimeBridgeAssembly));
        // Use the compiler's imports so calls such as Screen.Bar(key, Math.Clamp(...))
        // resolve to their actual method and participate in capability discovery.
        var compilation = CSharpCompilation.Create("SagaScriptSemanticEvidence",
            sourceData.Select(item => item.tree).Concat(packageCode.ParseTrees())
                .Append(SagaScriptCompiler.AttributeShimTree()),
            trustedAssemblies, new CSharpCompilationOptions(OutputKind.DynamicallyLinkedLibrary,
                nullableContextOptions: NullableContextOptions.Enable));
        foreach (var (sourceFile, relative, text, tree) in sourceData)
        {
            foreach (var parseError in tree.GetDiagnostics().Where(item => item.Severity == DiagnosticSeverity.Error))
            {
                var place = parseError.Location.GetLineSpan().StartLinePosition;
                diagnostics.Add(Error("Script.Worker.ParseFailed", relative,
                    $"{parseError.GetMessage(System.Globalization.CultureInfo.InvariantCulture)} ({parseError.Id})") with
                {
                    Line = place.Line + 1,
                    Column = place.Character + 1,
                });
            }
            var root = tree.GetCompilationUnitRoot();
            var model = compilation.GetSemanticModel(tree);
            foreach (var type in root.DescendantNodes().OfType<ClassDeclarationSyntax>())
            {
                if (model.GetDeclaredSymbol(type) is not INamedTypeSymbol typeSymbol) continue;
                var baseType = typeSymbol.BaseType;
                var derives = false;
                while (baseType is not null)
                {
                    if (baseType.ToDisplayString() == "SagaEngine.Scripting.SagaBehavior") { derives = true; break; }
                    baseType = baseType.BaseType;
                }
                if (!derives) continue;
                var declaringType = typeSymbol.ToDisplayString();
                var moduleAttributes = typeSymbol.GetAttributes().Where(attribute =>
                    attribute.AttributeClass?.ToDisplayString() ==
                        "SagaEngine.Scripting.SagaBehaviorModuleAttribute").ToArray();
                var behaviorModuleId = "";
                if (moduleAttributes.Length > 1)
                {
                    diagnostics.Add(Error("Script.Worker.BehaviorModuleAttributeDuplicate", relative,
                        "SagaBehaviorModule may be declared only once per behavior class."));
                }
                else if (moduleAttributes.Length == 1)
                {
                    var attribute = moduleAttributes[0];
                    behaviorModuleId = attribute.ConstructorArguments.Length == 1 &&
                        attribute.ConstructorArguments[0].Value is string value ? value : "";
                    if (!ValidBehaviorModuleId(behaviorModuleId))
                    {
                        diagnostics.Add(Error("Script.Worker.BehaviorModuleIdInvalid", relative,
                            "[SagaBehaviorModule] requires a lowercase behavior:// URI identity."));
                        behaviorModuleId = "";
                    }
                }
                // Creators never have to name a behavior: without [SagaBehaviorModule]
                // its id comes from the class name. An invalid attribute already
                // reported an error above and leaves the id empty.
                if (behaviorModuleId.Length == 0 && moduleAttributes.Length == 0)
                    behaviorModuleId = BehaviorIdentity.FromClassName(declaringType);
                var behaviorId = behaviorModuleId.Length > 0 ? behaviorModuleId : declaringType;
                var identityKind = behaviorModuleId.Length > 0
                    ? "CanonicalModuleMetadata" : "LegacyCSharpTypeIdentity";
                var declaredMethods = type.Members.OfType<MethodDeclarationSyntax>()
                    .Select(method => (Syntax: method, Symbol: model.GetDeclaredSymbol(method) as IMethodSymbol))
                    .Where(item => item.Symbol is not null)
                    .Select(item => (item.Syntax, Symbol: item.Symbol!))
                    .ToArray();
                var lifecycleMethods = declaredMethods
                    .Where(item => item.Symbol.IsOverride &&
                        item.Symbol.Name is "OnCreate" or "OnStart" or "OnUpdate" or "OnDestroy")
                    .ToArray();
                var lifecycle = lifecycleMethods
                    .Select(item => item.Syntax)
                    .Select(method => new WorkerMethod(method.Identifier.ValueText, Span(text, tree, method)))
                    .OrderBy(method => method.Name, StringComparer.Ordinal).ToArray();
                // Touch events are called from the update, so they are not
                // lifecycle methods, but what they reach needs capabilities too.
                var touchMethods = declaredMethods
                    .Where(item => item.Symbol.IsOverride &&
                        item.Symbol.Name is "OnTouch" or "OnTouchEnd")
                    .Select(item => item.Symbol)
                    .ToArray();
                // So is a click, which the runtime finds from the player's mouse.
                var clickMethods = declaredMethods
                    .Where(item => item.Symbol.IsOverride && item.Symbol.Name == "OnClick" &&
                        item.Symbol.Parameters.Length == 0)
                    .Select(item => item.Symbol)
                    .ToArray();
                // So are player joins and leaves, and RPCs another machine calls.
                var networkMethods = declaredMethods
                    .Where(item => (item.Symbol.IsOverride &&
                            item.Symbol.Name is "OnPlayerJoined" or "OnPlayerLeft") ||
                        item.Symbol.GetAttributes().Any(attribute =>
                            attribute.AttributeClass?.ContainingType?.ToDisplayString() ==
                                "SagaEngine.Scripting.Rpc"))
                    .Select(item => item.Symbol)
                    .ToArray();
                var actions = new List<WorkerAction>();
                var actionRoots = new List<IMethodSymbol>();
                foreach (var (method, methodSymbol) in declaredMethods)
                {
                    var actionData = methodSymbol.GetAttributes().FirstOrDefault(attribute =>
                        attribute.AttributeClass?.ToDisplayString() == "SagaEngine.Scripting.SagaActionAttribute");
                    if (actionData is null) continue;
                    if (methodSymbol.DeclaredAccessibility != Accessibility.Public || methodSymbol.IsStatic ||
                        !methodSymbol.ReturnsVoid || methodSymbol.Parameters.Length != 0)
                    {
                        diagnostics.Add(Error("Script.Worker.ActionNotInvocable", method.Identifier.GetLocation(),
                            $"{methodSymbol.Name} is marked [SagaAction], so it has to be written as " +
                            $"public void {methodSymbol.Name}() with nothing between the brackets."));
                        continue;
                    }
                    var actionAttribute = method.AttributeLists.SelectMany(list => list.Attributes)
                        .First(attribute => model.GetSymbolInfo(attribute).Symbol is IMethodSymbol constructor &&
                            constructor.ContainingType.ToDisplayString() == "SagaEngine.Scripting.SagaActionAttribute");
                    var actionId = actionAttribute.ArgumentList?.Arguments.FirstOrDefault()?.Expression is LiteralExpressionSyntax literal &&
                        literal.IsKind(SyntaxKind.StringLiteralExpression) ? literal.Token.ValueText : "";
                    if (string.IsNullOrWhiteSpace(actionId))
                    {
                        diagnostics.Add(Error("Script.Worker.ActionIdentityInvalid", relative,
                            "[SagaAction] requires a non-empty string action id."));
                        continue;
                    }
                    var steps = method.DescendantNodes().OfType<InvocationExpressionSyntax>()
                        .Where(invocation => model.GetSymbolInfo(invocation).Symbol is IMethodSymbol target &&
                            target.ContainingType.ToDisplayString() ==
                                "SagaEngine.Scripting.ScriptStatePort" &&
                            target.Name == "TrySetBool")
                        .Select((invocation, index) =>
                        {
                            var arguments = invocation.ArgumentList.Arguments;
                            var key = arguments.Count > 0 && model.GetConstantValue(arguments[0].Expression) is { HasValue: true, Value: string value }
                                ? value : "";
                            return new WorkerProjectionStep(
                            $"state://{behaviorId}/{actionId}/{index}", "StateMutation", "set boolean state",
                                key, Span(text, tree, invocation));
                        }).Where(step => step.StateKey.Length > 0).ToArray();
                    actions.Add(new WorkerAction(actionId, method.Identifier.ValueText,
                        "SagaEngine.Scripting.SagaActionAttribute", true, Span(text, tree, method), steps));
                    actionRoots.Add(methodSymbol);
                }
                var methodNodes = new Dictionary<IMethodSymbol, MethodDeclarationSyntax>(
                    SymbolEqualityComparer.Default);
                foreach (var item in declaredMethods)
                    methodNodes[item.Symbol.OriginalDefinition] = item.Syntax;
                var roots = lifecycleMethods.Select(item => item.Symbol).Concat(touchMethods)
                    .Concat(clickMethods)
                    .Concat(declaredMethods.Where(item => item.Symbol.IsOverride && BehaviorBlocks.IsPackageEvent(item.Symbol.Name))
                        .Select(item => item.Symbol))
                    .Concat(networkMethods).Concat(actionRoots)
                    .OrderBy(item => item.Locations.FirstOrDefault()?.SourceSpan.Start ?? int.MaxValue)
                    .ThenBy(item => item.ToDisplayString(), StringComparer.Ordinal)
                    .ToArray();
                var visited = new HashSet<IMethodSymbol>(SymbolEqualityComparer.Default);
                var stateAccesses = new SortedSet<(string Operation, string ValueType, string Key)>();
                var configurationAccesses =
                    new SortedSet<(string Operation, string ValueType, string Key)>();
                var inputAccesses =
                    new SortedSet<(string Operation, string ValueType, string Key)>();
                var entityIds = new SortedSet<string>(StringComparer.Ordinal);
                var runtimeRequests = new SortedSet<string>(StringComparer.Ordinal);
                var entityCapabilities = new SortedSet<string>(StringComparer.Ordinal);
                // Touches are found by the physics world.
                if (touchMethods.Length > 0) entityCapabilities.Add("World.Physics.ReadWrite");
                // Clicks are read from the player's input.
                if (clickMethods.Length > 0) entityCapabilities.Add("Gameplay.Input.Read");
                // Notes the inputs a call names in these parameters. A jump that
                // is always zero high needs no jump action.
                void ReadInput(SemanticModel model, InvocationExpressionSyntax invocation, IMethodSymbol target,
                    (string Parameter, string Kind, string Type)[] reads)
                {
                    foreach (var (parameter, kind, type) in reads)
                    {
                        if (parameter == "jumpAction" &&
                            ArgumentConstantValue(model, invocation, target, "jumpHeight") is { } height &&
                            Convert.ToSingle(height, CultureInfo.InvariantCulture) <= 0f)
                            continue;
                        var key = ArgumentConstant(model, invocation, target, parameter);
                        if (string.IsNullOrWhiteSpace(key))
                            diagnostics.Add(Error("Script.Worker.InputActionNotConstant", invocation,
                                $"Saga needs to know which input {target.Name} reads for {parameter} " +
                                "before the game starts. Write the input's name in quotes, such as \"move\"."));
                        else inputAccesses.Add((kind, type, key));
                    }
                }
                void Visit(IMethodSymbol methodSymbol)
                {
                    methodSymbol = methodSymbol.OriginalDefinition;
                    if (!visited.Add(methodSymbol) || !methodNodes.TryGetValue(methodSymbol, out var method))
                        return;
                    var invocations = method.DescendantNodes(node =>
                            node == method || node is not LocalFunctionStatementSyntax &&
                            node is not AnonymousFunctionExpressionSyntax)
                        .OfType<InvocationExpressionSyntax>()
                        .OrderBy(invocation => invocation.SpanStart)
                        .ToArray();
                    foreach (var invocation in invocations)
                    {
                        if (model.GetSymbolInfo(invocation).Symbol is not IMethodSymbol target)
                            continue;
                        target = target.OriginalDefinition;
                        // The UI package's Screen object writes every key of its screen.
                        if (target.ContainingType.ToDisplayString() == "SagaEngine.Scripting.ScriptUi" &&
                            target.Name == "ShowHere")
                        {
                            foreach (var (operation, valueType, stateKey) in UiScreenKeys.Writes)
                                stateAccesses.Add((operation, valueType, stateKey));
                            continue;
                        }
                        if (target.ContainingType.ToDisplayString() is
                            "SagaEngine.Scripting.ScriptStatePort" or "SagaEngine.Scripting.ScriptScreen" or
                            "SagaEngine.Scripting.ScriptScreens")
                        {
                            var access = target.Name switch
                            {
                                // The UI package's low level: the project's own screens.
                                "Show" or "Hide" or "SetText" when target.ContainingType.Name == "ScriptScreens"
                                    => ("SetString", "String"),
                                "SetNumber" or "Fill" when target.ContainingType.Name == "ScriptScreens"
                                    => ("SetDouble", "Double"),
                                "IsShown" when target.ContainingType.Name == "ScriptScreens" => ("GetString", "String"),
                                "TryGetBool" => ("GetBool", "Bool"),
                                "TryGetInt32" => ("GetInt32", "Int32"),
                                "TryGetDouble" => ("GetDouble", "Double"),
                                "TryGetString" => ("GetString", "String"),
                                "TryAddInt32" => ("AddInt32", "Int32"),
                                "TrySetBool" or "Flag" => ("SetBool", "Bool"),
                                "Number" when target.Parameters[1].Type.SpecialType == SpecialType.System_Int32
                                    => ("SetInt32", "Int32"),
                                "TrySetInt32" => ("SetInt32", "Int32"),
                                "TrySetDouble" or "Number" or "Bar" => ("SetDouble", "Double"),
                                "TrySetString" or "Text" => ("SetString", "String"),
                                _ => default,
                            };
                            if (access == default) continue;
                            // Resolve by parameter, including calls with reordered named arguments.
                            var call = model.GetOperation(invocation) as IInvocationOperation;
                            var key = call?.Arguments.FirstOrDefault(argument =>
                                argument.Parameter?.Ordinal == 0)?.Value.ConstantValue;
                            if (key is not { HasValue: true, Value: string stateKey } ||
                                string.IsNullOrWhiteSpace(stateKey) || stateKey.Contains('\0'))
                            {
                                diagnostics.Add(Error("Script.Worker.StateKeyNotConstant", invocation,
                                    $"Saga needs to know which value {target.Name} uses before the game starts. " +
                                    "Write the value's name here in quotes, such as \"coins\"."));
                                continue;
                            }
                            stateAccesses.Add((access.Item1, access.Item2, stateKey));
                            continue;
                        }
                        if (target.ContainingType.ToDisplayString() ==
                            "SagaEngine.Scripting.ScriptConfigurationPort")
                        {
                            var access = target.Name switch
                            {
                                "TryGetInt32" => ("GetInt32", "Int32"),
                                "TryGetDouble" => ("GetDouble", "Double"),
                                "TryGetString" => ("GetString", "String"),
                                _ => default,
                            };
                            if (access == default) continue;
                            var arguments = invocation.ArgumentList.Arguments;
                            var constant = arguments.Count > 0
                                ? model.GetConstantValue(arguments[0].Expression) : default;
                            if (!constant.HasValue || constant.Value is not string key ||
                                string.IsNullOrWhiteSpace(key))
                            {
                                diagnostics.Add(Error(
                                    "Script.Worker.ConfigurationKeyNotConstant", relative,
                                    "Reachable configuration keys must be non-empty compile-time strings."));
                                continue;
                            }
                            configurationAccesses.Add((access.Item1, access.Item2, key));
                            continue;
                        }
                        if (target.ContainingType.ToDisplayString() ==
                            "SagaEngine.Scripting.ScriptInputPort")
                        {
                            if (target.Name is "ActiveProfile" or "SelectProfile" or "ResetProfile"
                                or "GetBinding" or "Rebind" or "ResetBinding" or "BeginRebind"
                                or "CancelRebind" or "RebindStatus")
                            {
                                entityCapabilities.Add("Gameplay.Input.Rebind");
                                continue;
                            }
                            // The mouse cursor belongs to the whole game, not to one action.
                            if (target.Name is "LockCursor" or "IsCursorLocked" or "Clicked")
                            {
                                entityCapabilities.Add("Gameplay.Input.Read");
                                continue;
                            }
                            var access = target.Name switch
                            {
                                "PushContext" or "PopContext" or "IsContextActive" => (target.Name, "Bool"),
                                "IsPressed" => ("Pressed", "Bool"),
                                "IsHeld" => ("Held", "Bool"),
                                "IsReleased" => ("Released", "Bool"),
                                "TryGetValue" => ("GetValue", "Double"),
                                "Value" => ("GetValue", "Double"),
                                "Vector" or "TryGetVector" => ("GetVector", "Vector2"),
                                _ => default,
                            };
                            if (access == default) continue;
                            var arguments = invocation.ArgumentList.Arguments;
                            var constant = arguments.Count > 0
                                ? model.GetConstantValue(arguments[0].Expression) : default;
                            if (!constant.HasValue || constant.Value is not string key ||
                                string.IsNullOrWhiteSpace(key))
                            {
                                diagnostics.Add(Error("Script.Worker.InputActionNotConstant",
                                    arguments.Count > 0 ? arguments[0] : invocation,
                                    $"Saga needs to know which input {target.Name} reads before the game starts. " +
                                    "Write the input's name here in quotes, such as \"jump\"."));
                                continue;
                            }
                            inputAccesses.Add((access.Item1, access.Item2, key));
                            continue;
                        }
                        if (target.ContainingType.ToDisplayString() ==
                                "SagaEngine.Scripting.ScriptWorld" &&
                            target.Name is "TryFindEntity" or "Find" or "Clone")
                        {
                            var arguments = invocation.ArgumentList.Arguments;
                            // A Teleporter's destination belongs to each placed instance.
                            // Only a direct read of this behavior's string setting qualifies.
                            // The settings pass below records the configuration key.
                            if (target.Name == "Find" && arguments.Count == 1 &&
                                model.GetOperation(arguments[0].Expression) is IFieldReferenceOperation
                                {
                                    Instance: IInstanceReferenceOperation
                                        { ReferenceKind: InstanceReferenceKind.ContainingTypeInstance },
                                    Field: { Type.SpecialType: SpecialType.System_String } field
                                } &&
                                SymbolEqualityComparer.Default.Equals(field.ContainingType, typeSymbol) &&
                                IsSagaSetting(field))
                            {
                                entityCapabilities.Add("Gameplay.World.FindEntity");
                                continue;
                            }
                            var constant = arguments.Count > 0
                                ? model.GetConstantValue(arguments[0].Expression) : default;
                            if (!constant.HasValue || constant.Value is not string key ||
                                string.IsNullOrWhiteSpace(key))
                                diagnostics.Add(Error("Script.Worker.EntityIdNotConstant",
                                    arguments.Count > 0 ? arguments[0] : invocation,
                                    $"Saga needs to know which object World.{target.Name} names before the game starts. " +
                                    "Write the object's id here in quotes, such as \"door\"" +
                                    (target.Name == "Find"
                                        ? ", or read it from a public string field marked [SagaSetting]."
                                        : ".")));
                            else entityIds.Add(key);
                            if (target.Name == "Clone") entityCapabilities.Add("Gameplay.World.CreateEntity");
                            continue;
                        }
                        // Tween writes happen during later updates, on behalf of the behavior
                        // that started them. A number tween needs no world access.
                        if (target.ContainingType.ToDisplayString() == "SagaEngine.Scripting.ScriptTween")
                        {
                            if (target.Name is "MoveTo" or "MoveBy" or "RotateTo" or "RotateBy" or "ScaleTo")
                                entityCapabilities.Add("World.Transform.ReadWrite");
                            if (target.Name is "FadeTo" or "FadeIn" or "FadeOut")
                                entityCapabilities.Add("World.Appearance.ReadWrite");
                            continue;
                        }
                        // Replay uses the same entity operations as hand-written
                        // position, rotation, scale and visibility changes.
                        if (target.ContainingType.ToDisplayString() == "SagaEngine.Scripting.ScriptReplay")
                        {
                            if (target.Name is "StartRecording" or "Play")
                            {
                                entityCapabilities.Add("World.Transform.ReadWrite");
                                entityCapabilities.Add("Gameplay.World.FindEntity");
                            }
                            if (target.Name == "Play")
                            {
                                entityCapabilities.Add("World.Appearance.ReadWrite");
                                var ghost = ArgumentConstant(model, invocation, target, "ghost");
                                if (string.IsNullOrWhiteSpace(ghost))
                                    diagnostics.Add(Error("Script.Worker.EntityIdNotConstant", invocation,
                                        "Saga needs to know which object Replay.Play moves before the game starts. " +
                                        "Write the ghost object's id in quotes, such as \"ghost\"."));
                                else entityIds.Add(ghost);
                            }
                            continue;
                        }
                        // The Physics package (Physics and Bodies) reads and changes
                        // bodies, so it needs physics; its pushes and blasts also read
                        // where bodies stand. Without the capability the engine refused
                        // every call and the commands quietly did nothing.
                        if (target.ContainingType.ToDisplayString() is
                                "SagaEngine.Scripting.ScriptPhysics" or "SagaEngine.Scripting.ScriptBodies")
                        {
                            entityCapabilities.Add("World.Physics.ReadWrite");
                            entityCapabilities.Add("World.Transform.ReadWrite");
                            if (target.Name == "PushTowards")
                            {
                                entityCapabilities.Add("Gameplay.World.FindEntity");
                                var other = ArgumentConstant(model, invocation, target, "target");
                                if (string.IsNullOrWhiteSpace(other))
                                    diagnostics.Add(Error("Script.Worker.EntityIdNotConstant", invocation,
                                        "Saga needs to know which object Physics.PushTowards pushes toward before " +
                                        "the game starts. Write the object's id in quotes, such as \"goal\"."));
                                else entityIds.Add(other);
                            }
                            continue;
                        }
                        // The Camera package asks the engine's camera. Following needs
                        // to know which way the object faces, and walking where the
                        // camera looks also turns it and moves it through physics.
                        if (target.ContainingType.ToDisplayString() is
                                "SagaEngine.Scripting.ScriptCamera" or "SagaEngine.Scripting.ScriptCameraRig")
                        {
                            entityCapabilities.Add("World.Camera.Control");
                            if (target.Name is "ThirdPerson" or "FirstPerson" or "TurnWithInput" or "WalkWithInput")
                                entityCapabilities.Add("World.Transform.ReadWrite");
                            if (target.Name == "WalkWithInput") entityCapabilities.Add("World.Physics.ReadWrite");
                            if (target.Name is "LookAt" or "KeepInView" or "StopKeepingInView" &&
                                target.Parameters[0].Type.SpecialType == SpecialType.System_String)
                            {
                                var other = ArgumentConstant(model, invocation, target, "target");
                                if (string.IsNullOrWhiteSpace(other))
                                    diagnostics.Add(Error("Script.Worker.EntityIdNotConstant", invocation,
                                        $"Saga needs to know which object Camera.{target.Name} means before the game " +
                                        "starts. Write the object's id in quotes, such as \"boss\"."));
                                else entityIds.Add(other);
                            }
                            if (target.Name == "TurnWithInput")
                                ReadInput(model, invocation, target, [("lookAction", "GetVector", "Vector2")]);
                            else if (target.Name == "WalkWithInput")
                                ReadInput(model, invocation, target,
                                    [("moveAction", "GetVector", "Vector2"), ("jumpAction", "Pressed", "Bool")]);
                            continue;
                        }
                        if (target.ContainingType.ToDisplayString() is
                            "SagaEngine.Scripting.ScriptClone" or "SagaEngine.Scripting.ScriptCloneData")
                        {
                            // A behavior drives its own group after OnUpdate. Copies are activated,
                            // shown and moved here, then cleaned up through this same context.
                            if (target.Name is "Create" or "CreateMany" or "CreateRing" or "Spawn" or
                                "Split" or "Branch" or "StepInto" or "Visuals" or "Loop" or "Reverse" or "Once")
                            {
                                entityCapabilities.Add("Gameplay.World.CreateEntity");
                                entityCapabilities.Add("Gameplay.Entity.Active");
                                entityCapabilities.Add("World.Appearance.ReadWrite");
                                entityCapabilities.Add("World.Transform.ReadWrite");
                                if (target.Name is "Visuals" or "Loop" or "Reverse" or "Once" or "StepInto")
                                    entityCapabilities.Add("Gameplay.World.DestroyEntity");
                            }
                            if (target.Name is "DeleteSelf" or "DeleteAfter" or "Expire" or "Clear" or "Gather" or "Remove")
                                entityCapabilities.Add("Gameplay.World.DestroyEntity");
                            if (target.Name is "Orbit" or "Wedge" or "Spiral" or "MirrorXY" or "Trail" or "Draw" or
                                "Remember" or "PositionAgo" or "EchoNear")
                                entityCapabilities.Add("World.Transform.ReadWrite");
                            if (target.Name == "LinkColor") entityCapabilities.Add("World.Appearance.ReadWrite");
                            if (target.Name is "Spawn" or "MirrorXY" or "EchoNear")
                            {
                                entityCapabilities.Add("Gameplay.World.FindEntity");
                                var other = ArgumentConstant(model, invocation, target, "target");
                                if (string.IsNullOrWhiteSpace(other))
                                    diagnostics.Add(Error("Script.Worker.EntityIdNotConstant", invocation,
                                        $"Write the scene object for Clone.{target.Name} in quotes."));
                                else entityIds.Add(other);
                            }
                            continue;
                        }
                        // The Animation package moves a character's joints.
                        if (target.ContainingType.ToDisplayString() == "SagaEngine.Scripting.ScriptAnimation")
                        {
                            entityCapabilities.Add("World.Appearance.ReadWrite");
                            continue;
                        }
                        // The Subscene package plays other scenes inside this one.
                        if (target.ContainingType.ToDisplayString() == "SagaEngine.Scripting.ScriptSubscene")
                        {
                            entityCapabilities.Add("World.Subscene.Control");
                            continue;
                        }
                        if (target.ContainingType.ToDisplayString() == "SagaEngine.Scripting.ScriptWindows")
                        {
                            entityCapabilities.Add("Runtime.Windows");
                            if (target.Name == "SetCamera")
                            {
                                var other = ArgumentConstant(model, invocation, target, "target");
                                if (string.IsNullOrWhiteSpace(other))
                                    diagnostics.Add(Error("Script.Worker.EntityIdNotConstant", invocation,
                                        "Write the camera object's scene ID in quotes for Windows.SetCamera."));
                                else entityIds.Add(other);
                            }
                            continue;
                        }
                        if (target.ContainingType.ToDisplayString() == "SagaEngine.Scripting.ScriptWebcam")
                        {
                            entityCapabilities.Add("Device.Webcam");
                            continue;
                        }
                        // The Graphics package asks the engine's renderer.
                        if (target.ContainingType.ToDisplayString() is
                            "SagaEngine.Scripting.ScriptGraphics" or "SagaEngine.Scripting.ScriptRenderer")
                        {
                            entityCapabilities.Add("World.Graphics.Control");
                            if (target.Name == "FocusOn" &&
                                target.Parameters[0].Type.SpecialType == SpecialType.System_String)
                            {
                                var other = ArgumentConstant(model, invocation, target, "target");
                                if (string.IsNullOrWhiteSpace(other))
                                    diagnostics.Add(Error("Script.Worker.EntityIdNotConstant", invocation,
                                        "Saga needs to know which object Graphics.FocusOn means before the game " +
                                        "starts. Write the object's id in quotes, such as \"boss\"."));
                                else entityIds.Add(other);
                            }
                            continue;
                        }
                        if (target.ContainingType.ToDisplayString() == "SagaEngine.Scripting.ScriptMicrophone")
                        {
                            entityCapabilities.Add("World.Audio.Microphone");
                            if (target.Name == "PlayFrom")
                            {
                                var other = ArgumentConstant(model, invocation, target, "target");
                                if (string.IsNullOrWhiteSpace(other))
                                    diagnostics.Add(Error("Script.Worker.EntityIdNotConstant", invocation,
                                        "Write the scene object for Microphone.PlayFrom in quotes."));
                                else entityIds.Add(other);
                            }
                            continue;
                        }
                        // The Audio package asks the engine's sound mix.
                        if (target.ContainingType.ToDisplayString() is
                            "SagaEngine.Scripting.ScriptAudio" or "SagaEngine.Scripting.ScriptMixer")
                        {
                            entityCapabilities.Add("World.Audio.Mix");
                            continue;
                        }
                        // Walking moves the object through physics; walking with
                        // input also reads a move vector and, unless the jump is
                        // always zero high, a jump press. A game without jumping
                        // has no jump action in its input map, and the runtime
                        // refuses to start a behavior that reads a missing one.
                        if (target.ContainingType.ToDisplayString() == "SagaEngine.Scripting.SagaScript" &&
                            target.Name is "Walk" or "WalkWithInput")
                        {
                            entityCapabilities.Add("World.Physics.ReadWrite");
                            if (target.Name == "WalkWithInput")
                            {
                                ReadInput(model, invocation, target,
                                    [("moveAction", "GetVector", "Vector2"), ("jumpAction", "Pressed", "Bool")]);
                            }
                            continue;
                        }
                        // The behavior helpers that name another object by its
                        // scene id find it and read or change transforms.
                        // GameObject.Is("Coin") only compares, but names an object too.
                        if ((target.ContainingType.ToDisplayString() ==
                                "SagaEngine.Scripting.SagaScript" &&
                            target.Name is "IsNear" or "DistanceTo" or "Chase" or "Face" or "IsTouching" or
                                "Copy" or "CopyAt") ||
                            (target.ContainingType.ToDisplayString() == "SagaEngine.Scripting.GameObject" &&
                            target.Name == "Is" && target.Parameters is [{ Type.SpecialType: SpecialType.System_String }]))
                        {
                            var arguments = invocation.ArgumentList.Arguments;
                            var constant = arguments.Count > 0
                                ? model.GetConstantValue(arguments[0].Expression) : default;
                            if (!constant.HasValue || constant.Value is not string key ||
                                string.IsNullOrWhiteSpace(key))
                                diagnostics.Add(Error("Script.Worker.EntityIdNotConstant",
                                    arguments.Count > 0 ? arguments[0] : invocation,
                                    $"Saga needs to know which object {target.Name} names before the game starts. " +
                                    "Write the object's id here in quotes, such as \"coin\"."));
                            else entityIds.Add(key);
                            if (target.Name == "IsTouching")
                                entityCapabilities.Add("World.Physics.ReadWrite");
                            else if (target.Name is "Copy" or "CopyAt")
                            {
                                // A copy is made, then shown, switched on and, at a place, moved.
                                entityCapabilities.Add("Gameplay.World.CreateEntity");
                                entityCapabilities.Add("Gameplay.Entity.Active");
                                entityCapabilities.Add("World.Appearance.ReadWrite");
                                if (target.Name == "CopyAt") entityCapabilities.Add("World.Transform.ReadWrite");
                            }
                            else if (target.Name != "Is")
                                entityCapabilities.Add("World.Transform.ReadWrite");
                            continue;
                        }
                        // Sounds play through the game's sound engine.
                        if (target.ContainingType.ToDisplayString() == "SagaEngine.Scripting.ScriptSound" ||
                            (target.ContainingType.ToDisplayString() == "SagaEngine.Scripting.SagaScript" &&
                             target.Name == "PlaySound"))
                        {
                            entityCapabilities.Add("World.Audio.Play");
                            continue;
                        }
                        if (target.ContainingType.ToDisplayString() ==
                                "SagaEngine.Scripting.ScriptRuntimePort" &&
                            target.Name == "RequestExit")
                        {
                            runtimeRequests.Add("Exit");
                            continue;
                        }
                        if (target.ContainingType.ToDisplayString() ==
                                "SagaEngine.Scripting.ScriptWorld" &&
                            target.Name is "Spawn" or "TryCreateEntity")
                        {
                            entityCapabilities.Add("Gameplay.World.CreateEntity");
                            continue;
                        }
                        if (target.ContainingType.ToDisplayString() ==
                                "SagaEngine.Scripting.ScriptWorld" &&
                            target.Name is "LoadScene" or "RestartScene")
                        {
                            entityCapabilities.Add("Gameplay.World.LoadScene");
                            continue;
                        }
                        // Players can be dynamic. Zone links come from scene settings,
                        // not fixed ids embedded in the script. Keep ordinary Find strict.
                        if (target.Name is "TryAwardNearestPlayer" or "IsZoneOccupied" or "AreZonesOccupied" or
                            "TryUsePlayerKey" or "NearestCharacter" or "TryShieldNearestPlayer" or
                            "UpdatePlayerCheckpoint" or "RespawnPlayersInZone" &&
                            target.ContainingType.ToDisplayString() == "SagaEngine.Scripting.SagaScript")
                        {
                            entityCapabilities.Add("Gameplay.World.FindEntity");
                            entityCapabilities.Add("Gameplay.Entity.Active");
                            entityCapabilities.Add("World.Transform.ReadWrite");
                            continue;
                        }
                        // The player is put where the object named by the entry stands.
                        if (target.Name == "ArriveAtEntry" &&
                            target.ContainingType.ToDisplayString() is
                                "SagaEngine.Scripting.ScriptWorld" or "SagaEngine.Scripting.SagaScript")
                        {
                            entityCapabilities.Add("Gameplay.World.FindEntity");
                            entityCapabilities.Add("World.Transform.ReadWrite");
                            continue;
                        }
                        if (target.ContainingType.ToDisplayString() ==
                                "SagaEngine.Scripting.ScriptWorld" &&
                            target.Name == "Raycast")
                        {
                            entityCapabilities.Add("World.Physics.ReadWrite");
                            continue;
                        }
                        if (target.ContainingType.ToDisplayString() ==
                                "SagaEngine.Scripting.ScriptWorld" &&
                            target.Name == "Query")
                        {
                            entityCapabilities.Add("Gameplay.World.FindEntity");
                            continue;
                        }
                        if (SymbolEqualityComparer.Default.Equals(target.ContainingType, typeSymbol) &&
                            methodNodes.ContainsKey(target))
                            Visit(target);
                    }
                    // Entity members are properties as well as methods, so read every
                    // name that binds to a GameObject or EntityQuery member.
                    foreach (var name in method.DescendantNodes(node =>
                                 node == method || node is not LocalFunctionStatementSyntax &&
                                 node is not AnonymousFunctionExpressionSyntax)
                             .OfType<SimpleNameSyntax>())
                    {
                        var symbol = model.GetSymbolInfo(name).Symbol?.OriginalDefinition;
                        if (symbol?.ContainingType?.ToDisplayString() == "SagaEngine.Scripting.ScriptClock")
                        {
                            entityCapabilities.Add("Runtime.Time");
                            continue;
                        }
                        // Settings such as Graphics.Quality are read and written
                        // without a call.
                        if (symbol is IPropertySymbol && PackagePropertyCapability(symbol) is { } asked)
                            entityCapabilities.Add(asked);
                        if (symbol is not (IPropertySymbol or IMethodSymbol) ||
                            symbol.ContainingType?.ToDisplayString() is not
                                ("SagaEngine.Scripting.GameObject" or "SagaEngine.Scripting.EntityQuery"))
                            continue;
                        var capability = EntityMemberCapability(symbol.Name);
                        if (capability is not null) entityCapabilities.Add(capability);
                    }
                }
                foreach (var rootMethod in roots) Visit(rootMethod);
                // A [SagaSetting] field is filled from the object's own settings
                // before the behavior starts, so it is a configuration read too.
                foreach (var field in typeSymbol.GetMembers().OfType<IFieldSymbol>())
                {
                    if (!IsSagaSetting(field)) continue;
                    var setting = field.Type.SpecialType switch
                    {
                        SpecialType.System_Single => ("GetDouble", "Double"),
                        SpecialType.System_Double => ("GetDouble", "Double"),
                        SpecialType.System_Int32 => ("GetInt32", "Int32"),
                        SpecialType.System_String => ("GetString", "String"),
                        _ => default,
                    };
                    if (setting == default || field.IsStatic || field.IsReadOnly || field.IsConst ||
                        field.DeclaredAccessibility != Accessibility.Public)
                    {
                        var fieldSyntax = field.DeclaringSyntaxReferences.FirstOrDefault()?.GetSyntax();
                        var problem = $"{field.Name} is marked [SagaSetting], so it has to be a public float, " +
                            "double, int or string field that is not static or readonly, " +
                            $"such as public float {field.Name} = 1;";
                        diagnostics.Add(fieldSyntax is null
                            ? Error("Script.Worker.SettingInvalid", relative, problem)
                            : Error("Script.Worker.SettingInvalid", fieldSyntax, problem));
                        continue;
                    }
                    configurationAccesses.Add((setting.Item1, setting.Item2, field.Name));
                }
                var capabilities = new SortedSet<string>(StringComparer.Ordinal) { "Gameplay.State.ReadWrite" };
                if (text.Contains("TryGetPosition", StringComparison.Ordinal) ||
                    text.Contains("TrySetPosition", StringComparison.Ordinal))
                    capabilities.Add("World.Transform.ReadWrite");
                if (configurationAccesses.Count > 0)
                    capabilities.Add("Gameplay.Configuration.Read");
                foreach (var access in inputAccesses)
                    capabilities.Add(access.Operation is "PushContext" or "PopContext" or "IsContextActive"
                        ? "Gameplay.Input.Context" : "Gameplay.Input.Read");
                if (entityIds.Count > 0)
                    capabilities.Add("Gameplay.World.FindEntity");
                if (text.Contains("TrySetActive", StringComparison.Ordinal) ||
                    text.Contains("TryGetActive", StringComparison.Ordinal))
                    capabilities.Add("Gameplay.Entity.Active");
                if (runtimeRequests.Count > 0)
                    capabilities.Add("Runtime.Exit");
                capabilities.UnionWith(entityCapabilities);
                behaviors.Add(new WorkerBehavior(behaviorId, behaviorModuleId, declaringType,
                    identityKind, "csharp", declaringType, relative,
                    sourceHashes[relative], Span(text, tree, type), lifecycle,
                    actions.OrderBy(item => item.ActionId, StringComparer.Ordinal).ToArray(),
                    capabilities.ToArray(), stateAccesses.Select(item =>
                        new WorkerStateAccess(item.Operation, item.ValueType, item.Key)).ToArray(),
                    configurationAccesses.Select(item =>
                        new WorkerStateAccess(item.Operation, item.ValueType, item.Key)).ToArray(),
                    inputAccesses.Select(item =>
                        new WorkerStateAccess(item.Operation, item.ValueType, item.Key)).ToArray(),
                    entityIds.ToArray(), runtimeRequests.ToArray()));
            }
        }
        foreach (var duplicate in behaviors.GroupBy(item => item.BehaviorId, StringComparer.Ordinal).Where(group => group.Count() > 1))
            diagnostics.Add(Error("Script.Worker.BehaviorDuplicate", duplicate.Key, "Behavior identities must be unique."));
        foreach (var duplicate in behaviors.Where(item => item.BehaviorModuleId.Length > 0)
                     .GroupBy(item => item.BehaviorModuleId, StringComparer.Ordinal)
                     .Where(group => group.Count() > 1))
            diagnostics.Add(Error("Script.Worker.BehaviorModuleIdDuplicate", duplicate.Key,
                "Stable behavior module identities must be unique."));
        var sourceSymbols = behaviors.Select(item => item.SourceSymbolId).ToHashSet(StringComparer.Ordinal);
        foreach (var behavior in behaviors.Where(item => item.BehaviorModuleId.Length > 0 &&
                     sourceSymbols.Contains(item.BehaviorModuleId)))
            diagnostics.Add(Error("Script.Worker.BehaviorIdentityAliasConflict", behavior.BehaviorModuleId,
                "A stable behavior module id must not alias a C# source symbol identity."));
        foreach (var duplicate in behaviors.SelectMany(item => item.Actions.Select(action => action.ActionId))
                     .GroupBy(item => item, StringComparer.Ordinal).Where(group => group.Count() > 1))
            diagnostics.Add(Error("Script.Worker.ActionDuplicate", duplicate.Key, "Named action identities must be unique."));
        return behaviors.OrderBy(item => item.BehaviorId, StringComparer.Ordinal).ToArray();
    }

    private static void ValidateSceneBindings(ProjectSourceSelection selection,
        IReadOnlyList<WorkerBehavior> behaviors, List<WorkerDiagnostic> diagnostics)
    {
        if (selection.Project.Manifest is null) return;
        var byId = behaviors.ToDictionary(item => item.BehaviorId, StringComparer.Ordinal);
        var bySourceSymbol = behaviors.ToDictionary(item => item.SourceSymbolId, StringComparer.Ordinal);
        foreach (var scene in selection.Project.Manifest.Scenes.OrderBy(item => item.Id, StringComparer.Ordinal))
        {
            try
            {
                using var document = JsonDocument.Parse(File.ReadAllBytes(Path.Combine(selection.ProjectRoot, scene.Path)));
                var root = document.RootElement;
                if (root.TryGetProperty("entities", out var entities))
                {
                    var components = entities.EnumerateArray()
                        .SelectMany(entity => entity.GetProperty("components").EnumerateArray()).ToArray();
                    var attachmentIds = new HashSet<string>(StringComparer.Ordinal);
                    foreach (var component in components.Where(component =>
                                 component.GetProperty("type").GetString() == "BehaviorAttachment"))
                    {
                        var behaviorId = component.GetProperty("behaviorModuleId").GetString() ?? "";
                        var attachmentId = component.GetProperty("attachmentId").GetString() ?? "";
                        if (!attachmentIds.Add(attachmentId))
                            diagnostics.Add(Error("Script.Worker.SceneAttachmentDuplicate", scene.Path,
                                $"Scene contains duplicate attachment '{attachmentId}'."));
                        if (!byId.TryGetValue(behaviorId, out var behavior) ||
                            behavior.BehaviorModuleId.Length == 0)
                            diagnostics.Add(Error("Script.Worker.SceneBehaviorMissing", scene.Path,
                                $"The scene uses behavior '{behaviorId}', but no C# class has that id. " +
                                "If the class was renamed or deleted, attach the behavior again."));
                    }
                    foreach (var component in components.Where(component =>
                                 component.GetProperty("type").GetString() == "ScriptBehavior"))
                    {
                        var sourceSymbolId = component.GetProperty("behaviorTypeId").GetString() ?? "";
                        if (!bySourceSymbol.ContainsKey(sourceSymbolId))
                            diagnostics.Add(Error("Script.Worker.SceneLegacyBehaviorMissing", scene.Path,
                                $"Legacy scene reference does not resolve C# type '{sourceSymbolId}'."));
                    }
                }
                if (root.TryGetProperty("entities", out var bindingEntities))
                {
                    foreach (var binding in bindingEntities.EnumerateArray()
                                 .SelectMany(entity => entity.GetProperty("components").EnumerateArray())
                                 .Where(component => component.GetProperty("type").GetString() == "ScriptActionBinding"))
                    {
                        var isCanonical = binding.TryGetProperty("behaviorModuleId", out var moduleValue);
                        if (isCanonical && binding.TryGetProperty("behaviorTypeId", out _))
                        {
                            diagnostics.Add(Error("Script.Worker.SceneBindingIdentityAmbiguous", scene.Path,
                                "A scene binding cannot contain both behaviorModuleId and behaviorTypeId."));
                            continue;
                        }
                        var behaviorId = isCanonical ? moduleValue.GetString() ?? "" :
                            binding.GetProperty("behaviorTypeId").GetString() ?? "";
                        var actionId = binding.GetProperty("namedActionId").GetString() ?? "";
                        var found = isCanonical ? byId.TryGetValue(behaviorId, out var behavior) :
                            bySourceSymbol.TryGetValue(behaviorId, out behavior);
                        if (!found || behavior is null ||
                            !behavior.Actions.Any(action => action.ActionId == actionId))
                        {
                            diagnostics.Add(Error("Script.Worker.SceneActionMissing", scene.Path,
                                $"Scene binding '{actionId}' does not resolve to {behaviorId}."));
                        }
                    }
                }
            }
            catch (Exception exception) when (exception is JsonException or InvalidOperationException or KeyNotFoundException)
            {
                diagnostics.Add(Error("Script.Worker.SceneInvalid", scene.Path, exception.Message));
            }
        }
    }

    private static SagaScriptCompileResult Compile(ProjectSourceSelection selection, string staging,
        string runtimeBridgeAssembly, PackageCodeSet packageCode, bool development)
    {
        var analysis = new SagaScriptAnalyzer().Analyze(selection.SourceFiles, requireManifestReady: true);
        var assemblyName = "SagaProject_" + selection.Project.Manifest!.ProjectId.Replace("-", "", StringComparison.Ordinal);
        return SagaScriptCompiler.Compile(new SagaScriptCompileRequest
        {
            Analysis = analysis,
            SourceFiles = selection.SourceFiles,
            PackageSourceFiles = packageCode.Files
                .Select(file => (file.FullPath, file.DisplayPath)).ToArray(),
            ManifestOutputDirectory = Path.Combine(staging, "legacy-manifests"),
            ArtifactOutputDirectory = Path.Combine(staging, "compiled"),
            ProjectRoot = selection.ProjectRoot,
            AssemblyName = assemblyName,
            Development = development,
            RuntimeBridgeAssemblyPath = runtimeBridgeAssembly,
        });
    }

    private sealed class StaleWorkerResultException(string message) : Exception(message);

    private static (string ManifestHash, IReadOnlyList<PublishedWorkerArtifact> Artifacts) Publish(
        ProjectWorkerRequest request, ProjectSourceSelection selection,
        IReadOnlyList<WorkerSourceInput> originalSources, string sourceSetHash,
        IReadOnlyList<StagedWorkerArtifact> staged)
    {
        var outputRoot = Path.GetFullPath(request.OutputRoot);
        Directory.CreateDirectory(outputRoot);
        var published = new List<PublishedWorkerArtifact>();
        foreach (var artifact in staged.OrderBy(item => item.ArtifactId, StringComparer.Ordinal))
        {
            // A 16-digit hash prefix names the object directory, as for package
            // generations: full hashes push artifact paths past Windows
            // MAX_PATH. The manifest keeps the full hash, and a prefix
            // collision is caught below by the byte-hash check.
            var hashToken = artifact.ArtifactHash.Substring("sha256:".Length, 16);
            var relative = $"objects/{hashToken}/{artifact.FileName}";
            var target = Path.Combine(outputRoot, relative);
            if (!File.Exists(target)) WorkerFileSupport.AtomicWrite(target, artifact.Bytes);
            else if (CanonicalJson.HashFile(target) != artifact.ArtifactHash)
                throw new InvalidOperationException("Content-addressed object hash collision.");
            published.Add(new PublishedWorkerArtifact
            {
                ArtifactId = artifact.ArtifactId,
                Kind = artifact.Kind,
                ObjectPath = relative,
                ContentHash = artifact.ContentHash,
                ArtifactHash = artifact.ArtifactHash,
            });
        }
        PublicationBarrier();
        if (Cancelled(request)) throw new OperationCanceledException();
        if (!IsFresh(request, selection, originalSources))
            throw new StaleWorkerResultException("Verified worker inputs changed after object publication.");
        var manifestBytes = CanonicalJson.Serialize(new
        {
            schemaVersion = 1,
            tool = ToolInfo.Name,
            toolVersion = ToolInfo.Version,
            compilerVersion = typeof(CSharpCompilation).Assembly.GetName().Version?.ToString() ?? "unknown",
            projectId = request.Project.ProjectId,
            projectHash = request.Project.Hash,
            sourceRevision = request.SourceRevision,
            sourceSetHash,
            packageLockHash = request.PackageLock.Hash,
            packageGenerationId = request.PackageGenerationId,
            packageGenerationHash = request.PackageGenerationHash,
            packageGenerationManifestHash = request.PackageGenerationManifestHash,
            packageGraphHash = request.PackageGraphHash,
            referenceManifestHash = request.ReferenceManifest.Hash,
            apiSurfaceManifestHash = request.ApiSurfaceManifest.Hash,
            ownershipCatalogHash = request.OwnershipCatalog.Hash,
            runtimeBridgeLogicalReferenceId = request.RuntimeBridge.LogicalReferenceId,
            runtimeBridgeDescriptorHash = request.RuntimeBridge.DescriptorHash,
            runtimeBridgeAssemblyHash = request.RuntimeBridge.AssemblyHash,
            artifacts = published,
        });
        if (Cancelled(request)) throw new OperationCanceledException();
        if (!IsFresh(request, selection, originalSources))
            throw new StaleWorkerResultException("Verified worker inputs changed immediately before current publication.");
        WorkerFileSupport.AtomicWrite(Path.Combine(outputRoot, "manifests", "current.json"), manifestBytes);
        return (CanonicalJson.Hash(manifestBytes), published);
    }

    private static bool IsFresh(ProjectWorkerRequest request, ProjectSourceSelection selection,
        IReadOnlyList<WorkerSourceInput> originalSources)
    {
        if (CanonicalJson.HashFile(selection.Project.ManifestPath) != request.Project.Hash) return false;
        if (!CanonicalJson.Serialize(CanonicalSources(selection)).SequenceEqual(CanonicalJson.Serialize(originalSources))) return false;
        return InputFresh(request.PackageLock) && InputFresh(request.ReferenceManifest) &&
            InputFresh(request.ApiSurfaceManifest) && InputFresh(request.OwnershipCatalog) &&
            File.Exists(request.RuntimeBridge.DescriptorPath) && File.Exists(request.RuntimeBridge.AssemblyPath) &&
            CanonicalJson.HashFile(request.RuntimeBridge.DescriptorPath) == request.RuntimeBridge.DescriptorHash &&
            CanonicalJson.HashFile(request.RuntimeBridge.AssemblyPath) == request.RuntimeBridge.AssemblyHash;
    }

    private static bool InputFresh(WorkerVerifiedInput input) =>
        File.Exists(input.Path) && CanonicalJson.HashFile(input.Path) == input.Hash;

    private static void PublicationBarrier()
    {
        var barrier = Environment.GetEnvironmentVariable("SAGASCRIPT_PUBLICATION_BARRIER");
        if (string.IsNullOrWhiteSpace(barrier)) return;
        WorkerFileSupport.AtomicWrite(barrier + ".reached", Encoding.UTF8.GetBytes("reached\n"));
        var deadline = DateTime.UtcNow.AddSeconds(30);
        while (!File.Exists(barrier + ".release"))
        {
            if (DateTime.UtcNow >= deadline) throw new TimeoutException("SagaScript publication barrier timed out.");
            Thread.Sleep(10);
        }
    }

    private static ProjectWorkerResult Failure(ProjectWorkerRequest request, string failureClass,
        IEnumerable<WorkerDiagnostic> diagnostics, string sourceSetHash = "", bool cancelled = false,
        bool stale = false) => new()
    {
        OperationId = request.OperationId,
        SourceRevision = request.SourceRevision,
        Status = cancelled ? "Cancelled" : stale ? "StaleResult" : "Failed",
        FailureClass = failureClass,
        Cancelled = cancelled,
        Stale = stale,
        ProjectId = request.Project.ProjectId,
        ProjectHash = request.Project.Hash,
        SourceSetHash = sourceSetHash,
        PackageLockHash = request.PackageLock.Hash,
        PackageGenerationId = request.PackageGenerationId,
        PackageGenerationHash = request.PackageGenerationHash,
        PackageGenerationManifestHash = request.PackageGenerationManifestHash,
        PackageGraphHash = request.PackageGraphHash,
        ReferenceManifestHash = request.ReferenceManifest.Hash,
        ApiSurfaceManifestHash = request.ApiSurfaceManifest.Hash,
        OwnershipCatalogHash = request.OwnershipCatalog.Hash,
        RuntimeBridgeAssemblyHash = request.RuntimeBridge.AssemblyHash,
        Diagnostics = Sort(diagnostics),
    };

    private static int Finish(string path, ProjectWorkerResult result)
    {
        try { WorkerFileSupport.AtomicWrite(path, CanonicalJson.Serialize(result)); }
        catch (Exception exception) { Console.Error.WriteLine("sagascript worker result: " + exception.Message); return 2; }
        return result.Status == "Passed" ? 0 : 1;
    }

    private static void InitializeProgress(string path)
    {
        var full = Path.GetFullPath(path);
        Directory.CreateDirectory(Path.GetDirectoryName(full)!);
        File.WriteAllBytes(full, []);
    }

    private static void Progress(string path, ProjectWorkerRequest request, string stage)
    {
        var line = JsonSerializer.Serialize(new
        {
            schemaVersion = 1,
            operationId = request.OperationId,
            sourceRevision = request.SourceRevision,
            stage,
        }) + "\n";
        File.AppendAllText(path, line, new UTF8Encoding(false));
        var raw = Environment.GetEnvironmentVariable("SAGASCRIPT_WORKER_STAGE_DELAY_MS");
        if (int.TryParse(raw, out var delay) && delay > 0) Thread.Sleep(Math.Min(delay, 2000));
    }

    private static bool Cancelled(ProjectWorkerRequest request)
    {
        if (!File.Exists(request.Cancellation.Path)) return false;
        try
        {
            using var document = JsonDocument.Parse(File.ReadAllBytes(request.Cancellation.Path));
            return document.RootElement.GetProperty("operationId").GetString() == request.OperationId;
        }
        catch (Exception) { return false; }
    }

    private static string ResolveDistributionRoot(string verifiedDescriptorPath)
    {
        var descriptor = Path.GetFullPath(verifiedDescriptorPath);
        var cursor = new FileInfo(descriptor).Directory;
        while (cursor is not null)
        {
            if (cursor.Name == "Distribution" && cursor.Parent?.Name == "Engine")
            {
                var candidate = Path.GetFullPath(cursor.FullName);
                var prefix = candidate.TrimEnd(Path.DirectorySeparatorChar) +
                    Path.DirectorySeparatorChar;
                if (descriptor.StartsWith(prefix, StringComparison.Ordinal) &&
                    File.Exists(descriptor)) return candidate;
            }
            cursor = cursor.Parent;
        }
        throw new InvalidOperationException(
            "Trusted engine distribution root was not found from the verified RuntimeBridge descriptor.");
    }

    private static bool ValidBehaviorModuleId(string value)
    {
        const string prefix = "behavior://";
        if (!value.StartsWith(prefix, StringComparison.Ordinal) || value.Length <= prefix.Length ||
            value.Any(char.IsWhiteSpace) || value.Any(char.IsUpper)) return false;
        var body = value[prefix.Length..];
        var segments = body.Split('/');
        return segments.Length >= 2 && segments.All(segment => segment.Length > 0 &&
            segment[0] is >= 'a' and <= 'z' or >= '0' and <= '9' &&
            segment.All(ch => ch is >= 'a' and <= 'z' or >= '0' and <= '9' or '-' or '_' or '.'));
    }

    private static string AttributeName(AttributeSyntax attribute)
    {
        var name = attribute.Name.ToString().Split('.').Last();
        return name.EndsWith("Attribute", StringComparison.Ordinal) ? name[..^"Attribute".Length] : name;
    }

    private static SourceSpan Span(string text, SyntaxTree tree, SyntaxNode node)
    {
        var line = tree.GetLineSpan(node.Span);
        var startByte = Encoding.UTF8.GetByteCount(text.AsSpan(0, node.Span.Start));
        var endByte = startByte + Encoding.UTF8.GetByteCount(text.AsSpan(node.Span.Start, node.Span.Length));
        return new SourceSpan(line.StartLinePosition.Line + 1, line.StartLinePosition.Character + 1,
            line.EndLinePosition.Line + 1, line.EndLinePosition.Character + 1, startByte, endByte);
    }

    private static string RelativeSource(string root, string path)
    {
        if (string.IsNullOrWhiteSpace(path)) return "";
        // The compiler already names sources relative to the project.
        if (!Path.IsPathRooted(path)) return path.Replace('\\', '/');
        var relative = Path.GetRelativePath(Path.GetFullPath(root), Path.GetFullPath(path))
            .Replace(Path.DirectorySeparatorChar, '/');
        return relative.StartsWith("../", StringComparison.Ordinal) ? Path.GetFileName(path) : relative;
    }

    private static void RequireInput(WorkerVerifiedInput input, string name,
        List<WorkerDiagnostic> diagnostics)
    {
        Require(input.Path, name + ".path", diagnostics);
        RequireHash(input.Hash, name + ".hash", diagnostics);
    }

    /// <summary>
    /// The compile-time string passed for <paramref name="parameter"/>, by name or
    /// position, or its default when left out; null when it is not a constant.
    /// </summary>
    private static string? ArgumentConstant(SemanticModel model, InvocationExpressionSyntax invocation,
        IMethodSymbol method, string parameter) =>
        ArgumentConstantValue(model, invocation, method, parameter) as string;

    private static object? ArgumentConstantValue(SemanticModel model, InvocationExpressionSyntax invocation,
        IMethodSymbol method, string parameter)
    {
        var index = method.Parameters.IndexOf(method.Parameters.FirstOrDefault(p => p.Name == parameter)!);
        if (index < 0) return null;
        var arguments = invocation.ArgumentList.Arguments;
        ArgumentSyntax? argument = arguments.FirstOrDefault(a => a.NameColon?.Name.Identifier.Text == parameter);
        if (argument is null && index < arguments.Count && arguments[index].NameColon is null)
            argument = arguments[index];
        if (argument is null)
            return method.Parameters[index].HasExplicitDefaultValue
                ? method.Parameters[index].ExplicitDefaultValue : null;
        var constant = model.GetConstantValue(argument.Expression);
        return constant.HasValue ? constant.Value : null;
    }

    private static bool IsSagaSetting(IFieldSymbol field) =>
        field.GetAttributes().Any(attribute => attribute.AttributeClass?.ToDisplayString() ==
            "SagaEngine.Scripting.SagaSettingAttribute");

    /// <summary>The capability a package's property needs, or null for any other.</summary>
    private static string? PackagePropertyCapability(ISymbol member) => member.ContainingType?.ToDisplayString() switch
    {
        "SagaEngine.Scripting.ScriptGraphics" or "SagaEngine.Scripting.ScriptRenderer" => "World.Graphics.Control",
        "SagaEngine.Scripting.ScriptAudio" or "SagaEngine.Scripting.ScriptMixer" => "World.Audio.Mix",
        "SagaEngine.Scripting.ScriptMicrophone" => "World.Audio.Microphone",
        "SagaEngine.Scripting.ScriptWebcam" => "Device.Webcam",
        "SagaEngine.Scripting.ScriptCameraRig" => "World.Camera.Control",
        _ => null,
    };

    /// <summary>The capability a GameObject member needs, or null when it needs none.</summary>
    private static string? EntityMemberCapability(string member) => member switch
    {
        "Has" or "Parent" or "QueryInChildren" or "QueryInParents" or "FindInParents" =>
            "Gameplay.World.FindEntity",
        "WorldPosition" or "Position" or "Rotation" or "Scale" or "Move" or "Rotate" or
            "TryGetPosition" or "TrySetPosition" or "Positions" or "SetPositions" or
            "LookAt" or "MoveTowards" or "Forward" or "DistanceTo" or "IsNear" =>
            "World.Transform.ReadWrite",
        "Visible" or "VisibleInHierarchy" or "Color" or "LightColor" or "LightIntensity" or
            "LightRange" or "SpotAngle" or "PlayAnimation" or "StopAnimation" or "IsPlayingAnimation" or
            "AnimationFrame" or "AnimationEvent" =>
            "World.Appearance.ReadWrite",
        "Velocity" or "AngularVelocity" or "AddForce" or "AddImpulse" or "AddTorque" or "Raycast" or
            "IsTouching" or "Touching" or "Walk" =>
            "World.Physics.ReadWrite",
        "Active" or "ActiveInHierarchy" or "TryGetActive" or "TrySetActive" => "Gameplay.Entity.Active",
        "RequestUse" => "Gameplay.Interaction.Request",
        "PlaySound" => "World.Audio.Play",
        "Destroy" => "Gameplay.World.DestroyEntity",
        "Clone" => "Gameplay.World.CreateEntity",
        _ => null,
    };

    private static void ValidateObject(JsonElement value, string path, IReadOnlyList<string> allowed,
        List<WorkerDiagnostic> diagnostics)
    {
        if (value.ValueKind != JsonValueKind.Object)
        {
            diagnostics.Add(Error("Script.Worker.ObjectExpected", path, "Worker request field must be an object."));
            return;
        }
        var names = new HashSet<string>(StringComparer.Ordinal);
        foreach (var property in value.EnumerateObject())
        {
            if (!names.Add(property.Name))
                diagnostics.Add(Error("Script.Worker.DuplicateField", path + "." + property.Name,
                    "Worker request fields must be unique."));
            if (!allowed.Contains(property.Name, StringComparer.Ordinal))
                diagnostics.Add(Error("Script.Worker.UnknownField", path + "." + property.Name,
                    "Unknown worker request field."));
        }
    }

    private static void RequireHash(string value, string path, List<WorkerDiagnostic> diagnostics)
    {
        if (value.Length != 71 || !value.StartsWith("sha256:", StringComparison.Ordinal) ||
            !value[7..].All(ch => ch is >= '0' and <= '9' or >= 'a' and <= 'f'))
            diagnostics.Add(Error("Script.Worker.HashInvalid", path, "Expected lowercase sha256:<64-hex> hash."));
    }

    private static void Require(string value, string path, List<WorkerDiagnostic> diagnostics)
    {
        if (string.IsNullOrWhiteSpace(value))
            diagnostics.Add(Error("Script.Worker.FieldMissing", path, "Required worker request field is missing."));
    }

    private static WorkerDiagnostic Error(string code, string path, string message) => new()
    {
        Code = code,
        Path = path.Replace('\\', '/'),
        Message = message,
    };

    // A problem found in a script points at the place in the file, so the editor
    // can show the line and the creator can go straight to it.
    private static WorkerDiagnostic Error(string code, SyntaxNode at, string message) =>
        Error(code, at.GetLocation(), message);

    private static WorkerDiagnostic Error(string code, Location at, string message)
    {
        var place = at.GetLineSpan();
        return Error(code, place.Path, message) with
        {
            Line = place.StartLinePosition.Line + 1,
            Column = place.StartLinePosition.Character + 1,
        };
    }

    private static WorkerDiagnostic[] Sort(IEnumerable<WorkerDiagnostic> diagnostics) => diagnostics
        .OrderByDescending(item => item.Severity == "Error")
        .ThenBy(item => item.Code, StringComparer.Ordinal)
        .ThenBy(item => item.Path, StringComparer.Ordinal)
        .ThenBy(item => item.Message, StringComparer.Ordinal).ToArray();

}
