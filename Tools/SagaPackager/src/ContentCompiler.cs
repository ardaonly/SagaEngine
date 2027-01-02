// SPDX-License-Identifier: MPL-2.0

using System.Text.Json;
using System.Text.Json.Nodes;
using System.Text.RegularExpressions;
using SagaProjectKit.Core;

namespace SagaPackager;

internal sealed record ContentCompileArtifact
{
    public string ArtifactId { get; init; } = "";
    public string ArtifactType { get; init; } = "";
    public string ContentHash { get; init; } = "";
    public string FileHash { get; init; } = "";
    public string Path { get; init; } = "";
    public string SourceHash { get; init; } = "";
}

internal sealed record ContentCompileResult
{
    public int SchemaVersion { get; init; } = 1;
    public string Tool { get; init; } = "sagapack";
    public string ToolVersion { get; init; } = PackageCompatibility.RuntimeVersion;
    public string Command { get; init; } = "compile-content";
    public string Status { get; init; } = "Failed";
    public string ProjectId { get; init; } = "";
    public string ProjectHash { get; init; } = "";
    public string ManifestHash { get; init; } = "";
    public IReadOnlyList<ContentCompileArtifact> Artifacts { get; init; } = [];
    public IReadOnlyList<SagaProjectKit.Core.ProjectDiagnostic> Diagnostics { get; init; } = [];
}

internal static partial class ContentCompiler
{
    private const string ToolVersion = PackageCompatibility.RuntimeVersion;

    public static ContentCompileResult Compile(string projectInput, string outputRoot, string domain,
        string scriptManifestPath = "")
    {
        var load = new ProjectLoader().Load(projectInput, checkReferences: true);
        var diagnostics = load.Diagnostics.ToList();
        if (!load.Passed || load.Manifest is null)
        {
            return Failure(domain, load, diagnostics);
        }
        var artifacts = new List<(JsonObject Document, ContentCompileArtifact Entry)>();
        var assetHashes = new Dictionary<string, string>(StringComparer.Ordinal);
        try
        {
            if (domain is "assets" or "scenes" or "all")
            {
                foreach (var reference in load.Manifest.Assets.OrderBy(item => item.Id, StringComparer.Ordinal))
                {
                    CompileAsset(load.ProjectRoot, reference, artifacts, assetHashes, diagnostics);
                }
            }
            if (domain is "assets")
            {
                // The editor builds assets alone, and offers every built-in shape before
                // a scene uses one. Scene builds add only the shapes their scenes use.
                foreach (var primitive in BuiltinPrimitives)
                {
                    AddBuiltinPrimitive(primitive, artifacts, assetHashes);
                }
                foreach (var sprite in BuiltinSprites)
                {
                    AddBuiltinSprite(sprite, artifacts, assetHashes);
                }
                foreach (var terrain in BuiltinTerrains)
                {
                    for (var edges = 0; edges < 16; ++edges)
                    {
                        // Every set of the inside corners these sides allow, none first.
                        for (var corners = 0; corners < 16; ++corners)
                        {
                            if ((corners & ~BuiltinTerrainCornersPossible(edges)) == 0)
                                AddBuiltinTerrain(terrain, edges, corners, artifacts, assetHashes);
                        }
                    }
                }
            }
            if (domain is "scenes" or "all")
            {
                foreach (var reference in load.Manifest.Scenes.OrderBy(item => item.Id, StringComparer.Ordinal))
                {
                    CompileScene(load, reference, assetHashes, scriptManifestPath, artifacts, diagnostics);
                }
            }
            if (domain is "inputs" or "all")
            {
                foreach (var reference in load.Manifest.InputMaps.OrderBy(item => item.Id, StringComparer.Ordinal))
                {
                    CompileInput(load.ProjectRoot, reference, artifacts, diagnostics);
                }
            }
            if (domain is "ui" or "all")
            {
                var uiArtifact = UiContentCompiler.Compile(load, outputRoot, diagnostics);
                if (uiArtifact is not null)
                {
                    AddArtifact(uiArtifact, artifacts, null);
                }
            }
            if (domain is "audio" or "all")
            {
                var audioArtifact = AudioContentCompiler.Compile(load, outputRoot, diagnostics);
                if (audioArtifact is not null)
                {
                    AddArtifact(audioArtifact, artifacts, null);
                }
            }
        }
        catch (Exception exception)
        {
            diagnostics.Add(Error("Content.Compiler.InternalFailure", projectInput, exception.Message));
        }
        diagnostics = Sort(diagnostics);
        if (diagnostics.Any(item => item.Severity == "Error"))
        {
            return Failure(domain, load, diagnostics);
        }

        return ContentPublication.Publish(load, outputRoot, domain, artifacts, diagnostics);
    }

    /// Shapes that come with the engine: scenes use them by id without an asset
    /// file in the project. Each gives "<id>.mesh" and "<id>.material".
    private sealed record BuiltinPrimitive(string AssetId, string Shape, double[] Dimensions, double[] BaseColor);

    private const string BuiltinPrimitivePrefix = "saga.primitive.";

    private static readonly BuiltinPrimitive[] BuiltinPrimitives =
    [
        new(BuiltinPrimitivePrefix + "cube", "box", [1, 1, 1], [0.8, 0.8, 0.8, 1]),
        new(BuiltinPrimitivePrefix + "plane", "plane", [10, 10], [0.6, 0.6, 0.6, 1]),
        // The tiles a new Tilemap paints with: one cell wide, floors thin.
        new(BuiltinPrimitivePrefix + "tile-floor", "box", [1, 1, 0.1], [0.86, 0.88, 0.9, 1]),
        new(BuiltinPrimitivePrefix + "tile-wall", "box", [1, 1, 1], [0.42, 0.47, 0.55, 1]),
        new(BuiltinPrimitivePrefix + "tile-barrier", "box", [1, 1, 1], [0.45, 0.6, 0.8, 1]),
        new(BuiltinPrimitivePrefix + "tile-metal", "box", [1, 1, 1], [0.55, 0.58, 0.62, 1]),
        new(BuiltinPrimitivePrefix + "tile-grid", "box", [1, 1, 0.1], [0.93, 0.94, 0.95, 1]),
    ];

    private static void AddBuiltinPrimitive(BuiltinPrimitive primitive,
        List<(JsonObject Document, ContentCompileArtifact Entry)> artifacts, Dictionary<string, string> hashes)
    {
        if (hashes.ContainsKey(primitive.AssetId + ".mesh"))
        {
            return;
        }
        var definition = new JsonObject
        {
            ["assetId"] = primitive.AssetId,
            ["baseColor"] = new JsonArray(primitive.BaseColor.Select(item => JsonValue.Create(item)).ToArray()),
            ["dimensions"] = new JsonArray(primitive.Dimensions.Select(item => JsonValue.Create(item)).ToArray()),
            ["shape"] = primitive.Shape,
        };
        var sourceHash = CanonicalJson.Hash(CanonicalJson.Serialize(definition));
        JsonObject Provenance() => new()
        {
            ["author"] = "SagaEngine contributors",
            ["license"] = "MPL-2.0",
            ["origin"] = "SagaEngine built-in primitive",
        };
        AddArtifact(Artifact(primitive.AssetId + ".mesh", "renderer.mesh", sourceHash,
            BuildMeshPayload(primitive.Shape, primitive.Dimensions), Provenance(), ["renderer.solid"]), artifacts, hashes);
        AddArtifact(Artifact(primitive.AssetId + ".material", "renderer.material", sourceHash, new JsonObject
        {
            ["baseColor"] = new JsonArray(primitive.BaseColor.Select(item => JsonValue.Create(item)).ToArray()),
            ["shader"] = "renderer.solid",
        }, Provenance(), ["renderer.solid"]), artifacts, hashes);
    }

    /// Adds the built-in shape an artifact id names, such as saga.primitive.cube.mesh.
    private static void ResolveBuiltinPrimitive(string artifactId,
        List<(JsonObject Document, ContentCompileArtifact Entry)> artifacts, Dictionary<string, string> hashes)
    {
        var primitive = BuiltinPrimitives.FirstOrDefault(item =>
            artifactId == item.AssetId + ".mesh" || artifactId == item.AssetId + ".material");
        if (primitive is not null)
        {
            AddBuiltinPrimitive(primitive, artifacts, hashes);
        }
        else
        {
            ResolveBuiltinSprite(artifactId, artifacts, hashes);
        }
    }

    private static void CompileAsset(string root, SagaProjectKit.Core.ProjectReference reference,
        List<(JsonObject Document, ContentCompileArtifact Entry)> artifacts,
        Dictionary<string, string> hashes, List<SagaProjectKit.Core.ProjectDiagnostic> diagnostics)
    {
        var path = Path.Combine(root, reference.Path);
        using var source = Parse(path, "Asset.Source.ParseFailed", diagnostics);
        if (source is null)
        {
            return;
        }
        var value = source.RootElement;
        RejectUnknown(value, path, ["schemaVersion", "assetId", "kind", "geometry", "material", "provenance", "rig"], diagnostics);
        if (value.ValueKind != JsonValueKind.Object) return;
        var expectsModel = reference.Kind == "static-model";
        if (!value.TryGetProperty("schemaVersion", out var schema) || schema.ValueKind != JsonValueKind.Number ||
            !schema.TryGetInt32(out var version) || version < 1 || version > (expectsModel ? 2 : 1))
        {
            diagnostics.Add(Error("Content.Schema.VersionUnsupported", path,
                expectsModel ? "Static model schemaVersion must be 1 or 2." : "schemaVersion must be 1."));
            return;
        }
        var assetId = String(value, "assetId", path, diagnostics);
        if (assetId != reference.Id)
        {
            diagnostics.Add(Error("Asset.Source.IdMismatch", path, "Asset source id must match its project reference id."));
        }
        if (assetId.StartsWith(BuiltinPrimitivePrefix, StringComparison.Ordinal))
        {
            diagnostics.Add(Error("Asset.Source.IdReserved", path,
                $"Asset ids starting with {BuiltinPrimitivePrefix} name the engine's built-in shapes."));
            return;
        }
        var kind = String(value, "kind", path, diagnostics);
        var model = kind == "static-model";
        if ((!model && kind != "primitive") || model != expectsModel)
        {
            diagnostics.Add(Error("Asset.Source.KindUnsupported", path,
                "Use a primitive or a matching static-model asset reference."));
            return;
        }
        if (!value.TryGetProperty("geometry", out var geometry) || geometry.ValueKind != JsonValueKind.Object)
        {
            diagnostics.Add(Error("Asset.Source.GeometryMissing", path, "Asset geometry must be an object."));
            return;
        }
        // A character's first surface also carries its joints and animations.
        JsonObject? rigPayload = null;
        if (value.TryGetProperty("rig", out var rig))
        {
            rigPayload = model && version == 1 ? RigPayload(rig) : null;
            if (rigPayload is null)
            {
                diagnostics.Add(Error("Asset.Source.RigInvalid", path,
                    "Expected a model's joints, each after its parent, and animations with ordered, finite keys."));
                return;
            }
        }
        JsonObject meshPayload;
        JsonObject? paint = null;
        if (version == 2 && geometry.TryGetProperty("paint", out _))
        {
            paint = CompilePaint(geometry, path, diagnostics);
            if (paint is null) return;
            meshPayload = SpriteQuadPayload(4, 3, 0.5, 0.5);
        }
        else if (version == 2)
        {
            var compiled = geometry.TryGetProperty("quadMesh", out _)
                ? CompileQuadMesh(geometry, path, diagnostics)
                : CompileProfile(geometry, path, diagnostics);
            if (compiled is null) return;
            meshPayload = compiled;
        }
        else if (model)
        {
            RejectUnknown(geometry, path + "#geometry", ["verticesF32", "indicesU32", "jointsU8", "weightsF32"], diagnostics);
            if (!ValidModelGeometry(geometry))
            {
                diagnostics.Add(Error("Asset.Source.ModelGeometryInvalid", path,
                    "Expected finite position/normal/UV vertices and complete indexed triangles."));
                return;
            }
            meshPayload = TrianglePayload(geometry.GetProperty("verticesF32").GetString()!,
                geometry.GetProperty("indicesU32").GetString()!);
            if (!AddSkin(geometry, meshPayload))
            {
                diagnostics.Add(Error("Asset.Source.ModelSkinInvalid", path,
                    "Expected four joints and four weights that add up to one for every vertex."));
                return;
            }
        }
        else
        {
            RejectUnknown(geometry, path + "#geometry", ["shape", "dimensions"], diagnostics);
            var shape = String(geometry, "shape", path, diagnostics);
            var dimensions = NumberArray(geometry, "dimensions", path, diagnostics);
            if ((shape == "box" && dimensions.Count != 3) || (shape == "plane" && dimensions.Count != 2) ||
                (shape is not ("box" or "plane")))
            {
                diagnostics.Add(Error("Asset.Source.PrimitiveUnsupported", path,
                    "Primitive geometry must be a box with three dimensions or a plane with two dimensions."));
                return;
            }
            if (dimensions.Any(number => number <= 0))
            {
                diagnostics.Add(Error("Asset.Source.DimensionInvalid", path, "Primitive dimensions must be positive."));
                return;
            }
            meshPayload = BuildMeshPayload(shape, dimensions);
        }

        if (!value.TryGetProperty("material", out var material) || material.ValueKind != JsonValueKind.Object)
        {
            diagnostics.Add(Error("Asset.Source.MaterialMissing", path, "Asset material must be an object."));
            return;
        }
        RejectUnknown(material, path + "#material",
            model ? ["baseColor", "metallic", "roughness", "clearCoat", "clearCoatRoughness", "shaderDependency", "albedo", "surface"]
                  : ["baseColor", "metallic", "roughness", "clearCoat", "clearCoatRoughness", "shaderDependency"], diagnostics);
        if (model && material.TryGetProperty("albedo", out var image))
        {
            RejectUnknown(image, path + "#albedo", ["width", "height", "rgba8"], diagnostics);
            if (!ValidModelAlbedo(image))
            {
                diagnostics.Add(Error("Asset.Source.ModelAlbedoInvalid", path,
                    "Expected a bounded RGBA8 image matching the declared dimensions."));
                return;
            }
        }
        var color = NumberArray(material, "baseColor", path, diagnostics);
        var shader = String(material, "shaderDependency", path, diagnostics);
        if (paint is not null && (material.TryGetProperty("albedo", out _) ||
            !material.TryGetProperty("surface", out var paintSurface) || paintSurface.ValueKind != JsonValueKind.String ||
            !paintSurface.ValueEquals("sprite") ||
            color.Any(channel => channel != 1)))
        {
            diagnostics.Add(Error("Asset.Source.PaintInvalid", path, "Paint supplies its own unmodified sprite texture."));
            return;
        }
        if (color.Count != 4 || shader != "renderer.solid" ||
            (model && color.Any(channel => channel is < 0 or > 1)))
        {
            diagnostics.Add(Error("Asset.Source.MaterialUnsupported", path,
                "Materials require RGBA baseColor and renderer.solid."));
        }
        // A sprite's picture: drawn in its own colors, see-through, from both
        // sides and in its layer's order.
        string? surface = null;
        if (model && material.TryGetProperty("surface", out var surfaceValue))
        {
            if (surfaceValue.ValueKind != JsonValueKind.String || surfaceValue.GetString() != "sprite")
            {
                diagnostics.Add(Error("Asset.Source.MaterialSurfaceInvalid", path,
                    "A material surface must be \"sprite\" when it is given."));
            }
            else
            {
                surface = "sprite";
            }
        }
        var metallic = OptionalUnitNumber(material, "metallic", path, diagnostics);
        var roughness = OptionalUnitNumber(material, "roughness", path, diagnostics);
        var clearCoat = OptionalUnitNumber(material, "clearCoat", path, diagnostics);
        var clearCoatRoughness = OptionalUnitNumber(material, "clearCoatRoughness", path, diagnostics);

        if (!value.TryGetProperty("provenance", out var provenance) || provenance.ValueKind != JsonValueKind.Object)
        {
            diagnostics.Add(Error("Asset.Source.ProvenanceMissing", path, "Asset provenance must be an object."));
            return;
        }
        RejectUnknown(provenance, path + "#provenance", ["license", "author", "origin"], diagnostics);
        var license = String(provenance, "license", path, diagnostics);
        var author = String(provenance, "author", path, diagnostics);
        var origin = String(provenance, "origin", path, diagnostics);
        if (license.Length == 0 || author.Length == 0 || origin.Length == 0)
        {
            diagnostics.Add(Error("Asset.Source.ProvenanceGap", path,
                "Asset provenance requires SPDX expression, author, and origin."));
        }
        if (diagnostics.Any(item => item.Path.StartsWith(path, StringComparison.Ordinal) && item.Severity == "Error"))
        {
            return;
        }

        var sourceHash = CanonicalJson.HashFile(path);
        var meshId = assetId + ".mesh";
        var mesh = Artifact(meshId, "renderer.mesh", sourceHash, meshPayload, new JsonObject
        {
            ["author"] = author,
            ["license"] = license,
            ["origin"] = origin,
        }, ["renderer.solid"]);
        AddArtifact(mesh, artifacts, hashes);
        if (rigPayload is not null)
            AddArtifact(Artifact(assetId + ".rig", "animation.rig", sourceHash, rigPayload,
                new JsonObject { ["author"] = author, ["license"] = license, ["origin"] = origin }, []), artifacts, hashes);

        var materialPayload = new JsonObject
        {
            ["baseColor"] = new JsonArray(color.Select(item => JsonValue.Create(item)).ToArray()),
            ["shader"] = shader,
        };
        // Written only when the source sets them, so existing materials keep
        // their payload and content hash.
        if (metallic is double metallicValue)
        {
            materialPayload["metallic"] = metallicValue;
        }
        if (roughness is double roughnessValue)
        {
            materialPayload["roughness"] = roughnessValue;
        }
        if (clearCoat is double clearCoatValue)
        {
            materialPayload["clearCoat"] = clearCoatValue;
        }
        if (clearCoatRoughness is double clearCoatRoughnessValue)
        {
            materialPayload["clearCoatRoughness"] = clearCoatRoughnessValue;
        }
        if (paint is not null)
        {
            materialPayload["albedo"] = paint;
        }
        else if (model && material.TryGetProperty("albedo", out var albedo))
        {
            materialPayload["albedo"] = JsonNode.Parse(albedo.GetRawText());
        }
        if (surface is not null)
        {
            materialPayload["surface"] = surface;
        }
        var materialId = assetId + ".material";
        var materialArtifact = Artifact(materialId, "renderer.material", sourceHash, materialPayload,
            new JsonObject { ["author"] = author, ["license"] = license, ["origin"] = origin }, [shader]);
        AddArtifact(materialArtifact, artifacts, hashes);
    }

    private sealed record SemanticBehavior(string BehaviorModuleId, string SourceSymbolId,
        string SourceFile, string SourceHash,
        IReadOnlySet<string> Actions, IReadOnlySet<string> Capabilities, string ScriptArtifactLogicalId);

    private static void CompileScene(ProjectLoadResult load, SagaProjectKit.Core.ProjectReference reference,
        Dictionary<string, string> assetHashes,
        string scriptManifestPath,
        List<(JsonObject Document, ContentCompileArtifact Entry)> artifacts,
        List<SagaProjectKit.Core.ProjectDiagnostic> diagnostics)
    {
        var root = load.ProjectRoot;
        var path = Path.Combine(root, reference.Path);
        var errorCount = diagnostics.Count(item => item.Severity == "Error");
        var semantic = LoadSemanticEvidence(scriptManifestPath, load, diagnostics);
        using var source = Parse(path, "Scene.Source.ParseFailed", diagnostics);
        if (source is null)
        {
            return;
        }
        var value = source.RootElement;
        RejectUnknown(value, path, ["schemaVersion", "sceneId", "dimension", "entities"], diagnostics);
        var sceneSchema = RequireSceneSchema(value, path, diagnostics);
        // "2D" or "3D". From schema 3 the scene must say which, and the game
        // gets it too: a 2D scene's bodies stay on the X/Y plane.
        var sceneDimension = "3D";
        if (value.TryGetProperty("dimension", out var dimension))
        {
            if (dimension.ValueKind != JsonValueKind.String || dimension.GetString() is not ("2D" or "3D"))
                diagnostics.Add(Error("Scene.Source.DimensionInvalid", path + "#dimension",
                    "dimension must be \"2D\" or \"3D\"."));
            else sceneDimension = dimension.GetString()!;
        }
        else if (sceneSchema >= 3)
            diagnostics.Add(Error("Scene.Source.DimensionMissing", path + "#dimension",
                "A schema 3 scene must say whether it is \"2D\" or \"3D\"."));
        var sceneId = String(value, "sceneId", path, diagnostics);
        if (sceneId != reference.Id)
        {
            diagnostics.Add(Error("Scene.Source.IdMismatch", path, "Scene id must match its project reference id."));
        }
        var entities = new List<JsonObject>();
        var entityIds = new HashSet<string>(StringComparer.Ordinal);
        var parents = new Dictionary<string, string>(StringComparer.Ordinal);
        var eventReferences = new List<(string Source, string Target, string Subject)>();
        var jointReferences = new List<(string Owner, string Connected)>();
        var attachmentIds = new Dictionary<string, string>(StringComparer.Ordinal);
        var attachmentReferences = new List<(string Attachment, string Module, string Subject)>();
        var tileEntities = new List<JsonObject>();
        // Schema 3: what each object is, and where it lives.
        var places = new Dictionary<string, string>(StringComparer.Ordinal);
        if (!value.TryGetProperty("entities", out var entityArray) || entityArray.ValueKind != JsonValueKind.Array)
        {
            diagnostics.Add(Error("Scene.Source.EntitiesMissing", path, "Scene entities must be an array."));
            return;
        }
        var foldlight = load.Manifest!.Dependencies.Any(dependency =>
            dependency.Source is null && dependency.PackageId == "com.saga.foldlight" &&
            dependency.Version == PackageCompatibility.RuntimeVersion && dependency.Modules.Contains("foldlight.scene"));
        foreach (var entity in entityArray.EnumerateArray())
        {
            RejectUnknown(entity, path + "#entity", sceneSchema >= 3
                ? ["entityId", "name", "kind", "place", "parentEntityId", "components"]
                : ["entityId", "name", "parentEntityId", "components"], diagnostics);
            var entityId = String(entity, "entityId", path, diagnostics);
            var name = String(entity, "name", path, diagnostics);
            var kind = "";
            var place = "";
            if (sceneSchema >= 3)
            {
                kind = String(entity, "kind", entityId, diagnostics);
                place = String(entity, "place", entityId, diagnostics);
                if (kind.Length > 0 && !SceneObjectKinds.Contains(kind))
                    diagnostics.Add(Error("Scene.Entity.KindUnknown", entityId,
                        $"Unknown object kind: {kind}. Use one of {string.Join(", ", SceneObjectKinds)}."));
                if (place.Length > 0 && !ScenePlaces.Contains(place))
                    diagnostics.Add(Error("Scene.Entity.PlaceUnknown", entityId,
                        $"Unknown place: {place}. Use World, ServerStorage or PlayerTemplate."));
                places[entityId] = place;
            }
            if (!entityIds.Add(entityId))
                diagnostics.Add(Error("Scene.Entity.DuplicateId", entityId, "Scene entity identities must be unique."));
            var parentId = entity.TryGetProperty("parentEntityId", out var parentValue) && parentValue.ValueKind == JsonValueKind.String
                ? parentValue.GetString() ?? "" : "";
            if (parentValue.ValueKind is not (JsonValueKind.Undefined or JsonValueKind.String))
                diagnostics.Add(Error("Scene.Entity.ParentInvalid", entityId, "parentEntityId must be a string when present."));
            if (parentId.Length > 0) parents[entityId] = parentId;
            var components = new List<JsonObject>();
            var componentTypes = new HashSet<string>(StringComparer.Ordinal);
            var jointCount = 0;
            var entityBehaviorModules = new HashSet<string>(StringComparer.Ordinal);
            if (!entity.TryGetProperty("components", out var componentArray) || componentArray.ValueKind != JsonValueKind.Array)
            {
                diagnostics.Add(Error("Scene.Source.ComponentsMissing", entityId, "Entity components must be an array."));
                continue;
            }
            foreach (var component in componentArray.EnumerateArray())
            {
                var type = String(component, "type", entityId, diagnostics);
                // An entity may run several behaviors, each of a different module.
                var repeatable = type is "ScriptActionBinding" or "ScriptEventBinding" or "BehaviorAttachment" or "Joint2D";
                if (!repeatable && !componentTypes.Add(type))
                {
                    diagnostics.Add(Error("Scene.Component.DuplicateType", entityId + "#" + type,
                        "Singular scene component types may occur only once per entity."));
                    continue;
                }
                switch (type)
                {
                    case "Transform":
                        RejectUnknown(component, entityId + "#Transform", ["type", "position", "rotation", "scale"], diagnostics);
                        if (NumberArray(component, "position", entityId, diagnostics).Count != 3 ||
                            NumberArray(component, "rotation", entityId, diagnostics).Count != 4 ||
                            NumberArray(component, "scale", entityId, diagnostics).Count != 3)
                        {
                            diagnostics.Add(Error("Scene.Component.TransformInvalid", entityId,
                                "Transform requires position[3], rotation[4], and scale[3]."));
                        }
                        components.Add(JsonNode.Parse(component.GetRawText())!.AsObject());
                        break;
                    case "Camera":
                        var projection = String(component, "projection", entityId, diagnostics);
                        // A perspective camera has a field of view; an
                        // orthographic one (2D) has a size: half the height
                        // it shows, in meters.
                        var orthographic = projection == "Orthographic";
                        RejectUnknown(component, entityId + "#Camera", orthographic
                            ? ["type", "projection", "primary", "orthographicSize", "nearClip", "farClip"]
                            : ["type", "projection", "primary", "verticalFovDegrees", "nearClip", "farClip"], diagnostics);
                        var spread = Number(component, orthographic ? "orthographicSize" : "verticalFovDegrees",
                            entityId, diagnostics);
                        var nearClip = Number(component, "nearClip", entityId, diagnostics);
                        var farClip = Number(component, "farClip", entityId, diagnostics);
                        var spreadValid = orthographic ? spread > 0 : projection == "Perspective" && spread > 0 && spread < 180;
                        if (!spreadValid || nearClip <= 0 || farClip <= nearClip ||
                            !component.TryGetProperty("primary", out var primary) || primary.ValueKind is not (JsonValueKind.True or JsonValueKind.False))
                            diagnostics.Add(Error("Scene.Component.CameraInvalid", entityId,
                                "Camera requires primary, 0<nearClip<farClip, and either Perspective with 0<FOV<180 or Orthographic with orthographicSize>0."));
                        components.Add(JsonNode.Parse(component.GetRawText())!.AsObject());
                        break;
                    case "DirectionalLight":
                        RejectUnknown(component, entityId + "#DirectionalLight",
                            ["type", "color", "intensity", "castsShadows"], diagnostics);
                        var lightColor = NumberArray(component, "color", entityId, diagnostics);
                        var intensity = Number(component, "intensity", entityId, diagnostics);
                        if (lightColor.Count != 3 || lightColor.Any(item => item < 0) || intensity < 0 ||
                            !component.TryGetProperty("castsShadows", out var shadows) || shadows.ValueKind is not (JsonValueKind.True or JsonValueKind.False))
                            diagnostics.Add(Error("Scene.Component.DirectionalLightInvalid", entityId,
                                "DirectionalLight requires non-negative color[3], intensity, and castsShadows."));
                        components.Add(JsonNode.Parse(component.GetRawText())!.AsObject());
                        break;
                    case "MeshRenderer":
                        RejectUnknown(component, entityId + "#MeshRenderer", ["type", "meshAssetId", "materialAssetId"], diagnostics);
                        var meshId = String(component, "meshAssetId", entityId, diagnostics);
                        var materialId = String(component, "materialAssetId", entityId, diagnostics);
                        ResolveBuiltinPrimitive(meshId, artifacts, assetHashes);
                        ResolveBuiltinPrimitive(materialId, artifacts, assetHashes);
                        if (!assetHashes.TryGetValue(meshId, out var meshHash) ||
                            !assetHashes.TryGetValue(materialId, out var materialHash))
                        {
                            diagnostics.Add(Error("Scene.Asset.Unresolved", entityId,
                                "MeshRenderer references an asset that did not compile."));
                            break;
                        }
                        components.Add(new JsonObject
                        {
                            ["materialAssetId"] = materialId,
                            ["materialHash"] = materialHash,
                            ["meshAssetId"] = meshId,
                            ["meshHash"] = meshHash,
                            ["type"] = type,
                        });
                        break;
                    case "ScriptBehavior":
                        RejectUnknown(component, entityId + "#ScriptBehavior",
                            ["type", "behaviorTypeId", "authoringSource", "instanceConfiguration", "requiredCapabilities"], diagnostics);
                        var legacyTypeId = String(component, "behaviorTypeId", entityId, diagnostics);
                        var legacySource = String(component, "authoringSource", entityId, diagnostics);
                        if (!ProjectLoader.IsProjectRelative(legacySource) ||
                            legacySource.Contains("..", StringComparison.Ordinal) ||
                            !File.Exists(Path.Combine(root, legacySource)))
                            diagnostics.Add(Error("Scene.Script.Missing", legacySource,
                                "Legacy ScriptBehavior authoring source is missing or unsafe."));
                        if (!semantic.TryGetValue(legacyTypeId, out var legacyBehavior) ||
                            legacyBehavior.BehaviorModuleId.Length != 0 ||
                            legacyBehavior.SourceFile != legacySource ||
                            legacyBehavior.SourceHash != CanonicalJson.HashFile(
                                Path.Combine(root, legacySource)))
                            diagnostics.Add(Error("Scene.Script.SemanticEvidenceMismatch", legacyTypeId,
                                "Legacy type identity must match bounded verified C# semantic evidence."));
                        var legacyCapabilities = StringArray(
                            component, "requiredCapabilities", entityId, diagnostics);
                        if (legacyBehavior is not null && legacyCapabilities.Any(
                                item => !legacyBehavior.Capabilities.Contains(item)))
                            diagnostics.Add(Error("Scene.Script.CapabilityMissing", legacyTypeId,
                                "Required capability is absent from the verified SagaScript manifest."));
                        if (!component.TryGetProperty("instanceConfiguration", out var legacyConfiguration) ||
                            legacyConfiguration.ValueKind != JsonValueKind.Object)
                            diagnostics.Add(Error("Scene.Script.ConfigurationInvalid", legacyTypeId,
                                "instanceConfiguration must be an object."));
                        components.Add(new JsonObject
                        {
                            ["behaviorTypeId"] = legacyTypeId,
                            ["instanceConfiguration"] = legacyConfiguration.ValueKind == JsonValueKind.Object
                                ? JsonNode.Parse(legacyConfiguration.GetRawText()) : new JsonObject(),
                            ["requiredCapabilities"] = new JsonArray(legacyCapabilities
                                .Order(StringComparer.Ordinal).Select(item => JsonValue.Create(item)).ToArray()),
                            ["scriptArtifactLogicalId"] = legacyBehavior?.ScriptArtifactLogicalId ?? "",
                            ["type"] = "ScriptBehavior",
                        });
                        break;
                    case "BehaviorAttachment":
                        RejectUnknown(component, entityId + "#BehaviorAttachment",
                            ["type", "attachmentId", "behaviorModuleId", "instanceConfiguration", "requiredCapabilities", "enabled"], diagnostics);
                        var attachmentId = String(component, "attachmentId", entityId, diagnostics);
                        var behaviorModuleId = String(component, "behaviorModuleId", entityId, diagnostics);
                        if (!attachmentIds.TryAdd(attachmentId, behaviorModuleId))
                            diagnostics.Add(Error("Scene.BehaviorAttachment.DuplicateId", attachmentId,
                                "Behavior attachment identities must be unique in a scene."));
                        if (!entityBehaviorModules.Add(behaviorModuleId))
                            diagnostics.Add(Error("Scene.BehaviorAttachment.DuplicateModule", entityId + "#" + behaviorModuleId,
                                "An entity may hold each behavior module only once."));
                        var requiredCapabilities = StringArray(component, "requiredCapabilities", entityId, diagnostics);
                        if (!semantic.TryGetValue(behaviorModuleId, out var behavior) ||
                            behavior.BehaviorModuleId.Length == 0)
                            diagnostics.Add(Error("Scene.Script.SemanticEvidenceMismatch", behaviorModuleId,
                                "Behavior module must match canonical verified SagaScript semantic evidence."));
                        // The script decides what it needs. A capability the scene still
                        // lists after the script stopped using it is dropped, not an error.
                        List<string> staleCapabilities = behavior is null ? []
                            : requiredCapabilities.Where(item => !behavior.Capabilities.Contains(item)).ToList();
                        if (staleCapabilities.Count != 0)
                        {
                            diagnostics.Add(Warning("Scene.Script.CapabilityUnused", behaviorModuleId,
                                $"'{name}' lists {string.Join(", ", staleCapabilities)} for '{behaviorModuleId}', " +
                                "which its script no longer uses. They were left out."));
                            requiredCapabilities = requiredCapabilities.Except(staleCapabilities).ToList();
                        }
                        if (!component.TryGetProperty("instanceConfiguration", out var configuration) || configuration.ValueKind != JsonValueKind.Object)
                            diagnostics.Add(Error("Scene.Script.ConfigurationInvalid", behaviorModuleId,
                                "instanceConfiguration must be an object."));
                        var attachmentEnabled = component.TryGetProperty("enabled", out var enabledValue) &&
                            enabledValue.ValueKind is JsonValueKind.True or JsonValueKind.False
                            ? enabledValue.GetBoolean() : false;
                        if (enabledValue.ValueKind is not (JsonValueKind.True or JsonValueKind.False))
                            diagnostics.Add(Error("Scene.Script.EnabledInvalid", attachmentId,
                                "BehaviorAttachment enabled must be boolean."));
                        components.Add(new JsonObject
                        {
                            ["attachmentId"] = attachmentId,
                            ["behaviorModuleId"] = behaviorModuleId,
                            ["enabled"] = attachmentEnabled,
                            ["instanceConfiguration"] = configuration.ValueKind == JsonValueKind.Object
                                ? JsonNode.Parse(configuration.GetRawText()) : new JsonObject(),
                            ["requiredCapabilities"] = new JsonArray(requiredCapabilities.Order(StringComparer.Ordinal)
                                .Select(item => JsonValue.Create(item)).ToArray()),
                            ["scriptArtifactLogicalId"] = behavior?.ScriptArtifactLogicalId ?? "",
                            ["type"] = "BehaviorAttachment",
                        });
                        break;
                    case "ScriptActionBinding":
                        var legacyActionBinding = component.TryGetProperty("behaviorTypeId", out _);
                        RejectUnknown(component, entityId + "#ScriptActionBinding", legacyActionBinding
                            ? ["type", "inputActionId", "behaviorTypeId", "namedActionId"]
                            : ["type", "inputActionId", "behaviorModuleId", "targetAttachmentId", "namedActionId"], diagnostics);
                        var inputActionId = String(component, "inputActionId", entityId, diagnostics);
                        var bindingBehaviorId = String(component,
                            legacyActionBinding ? "behaviorTypeId" : "behaviorModuleId", entityId, diagnostics);
                        var targetAttachmentId = legacyActionBinding ? "" :
                            String(component, "targetAttachmentId", entityId, diagnostics);
                        var namedActionId = String(component, "namedActionId", entityId, diagnostics);
                        if (!semantic.TryGetValue(bindingBehaviorId, out var bindingBehavior) ||
                            !bindingBehavior.Actions.Contains(namedActionId))
                            diagnostics.Add(Error("Scene.Binding.Unresolved", bindingBehaviorId + "." + namedActionId,
                                "Named action must exist and be publicly invocable in verified SagaScript semantic evidence."));
                        if (!legacyActionBinding)
                            attachmentReferences.Add((targetAttachmentId, bindingBehaviorId, entityId));
                        var actionBinding = new JsonObject
                        {
                            [legacyActionBinding ? "behaviorTypeId" : "behaviorModuleId"] = bindingBehaviorId,
                            ["inputActionId"] = inputActionId,
                            ["namedActionId"] = namedActionId,
                            ["type"] = type,
                        };
                        if (!legacyActionBinding) actionBinding["targetAttachmentId"] = targetAttachmentId;
                        components.Add(actionBinding);
                        break;
                    case "TriggerParticipant" when sceneSchema >= 2:
                        RejectUnknown(component, entityId + "#TriggerParticipant",
                            ["type", "bounds", "category"], diagnostics);
                        var participantBounds = NumberArray(component, "bounds", entityId, diagnostics);
                        var category = String(component, "category", entityId, diagnostics);
                        if (participantBounds.Count != 3 || participantBounds.Any(number => number <= 0))
                            diagnostics.Add(Error("Scene.Trigger.ParticipantBoundsInvalid", entityId,
                                "TriggerParticipant requires finite positive box bounds[3]."));
                        components.Add(JsonNode.Parse(component.GetRawText())!.AsObject());
                        break;
                    case "TriggerVolume" when sceneSchema >= 2:
                        RejectUnknown(component, entityId + "#TriggerVolume",
                            ["type", "bounds", "enabled", "acceptedCategory"], diagnostics);
                        var volumeBounds = NumberArray(component, "bounds", entityId, diagnostics);
                        var acceptedCategory = String(component, "acceptedCategory", entityId, diagnostics);
                        if (volumeBounds.Count != 3 || volumeBounds.Any(number => number <= 0) ||
                            !component.TryGetProperty("enabled", out var enabled) ||
                            enabled.ValueKind is not (JsonValueKind.True or JsonValueKind.False))
                            diagnostics.Add(Error("Scene.Trigger.VolumeInvalid", entityId,
                                "TriggerVolume requires finite positive box bounds[3], enabled, and acceptedCategory."));
                        components.Add(JsonNode.Parse(component.GetRawText())!.AsObject());
                        break;
                    case "RigidBody" when sceneSchema >= 2:
                        RejectUnknown(component, entityId + "#RigidBody",
                            ["type", "bodyType", "mass", "linearDamping", "angularDamping", "gravityScale", "fixedRotation"], diagnostics);
                        var bodyType = String(component, "bodyType", entityId, diagnostics);
                        var mass = Number(component, "mass", entityId, diagnostics);
                        var linearDamping = Number(component, "linearDamping", entityId, diagnostics);
                        var angularDamping = Number(component, "angularDamping", entityId, diagnostics);
                        var gravityScale = Number(component, "gravityScale", entityId, diagnostics);
                        if (bodyType is not ("Dynamic" or "Kinematic" or "Static") || !(mass > 0) ||
                            !(linearDamping >= 0) || !(angularDamping >= 0) || !double.IsFinite(gravityScale) ||
                            !component.TryGetProperty("fixedRotation", out var fixedRotation) ||
                            fixedRotation.ValueKind is not (JsonValueKind.True or JsonValueKind.False))
                            diagnostics.Add(Error("Scene.Component.RigidBodyInvalid", entityId,
                                "RigidBody requires Dynamic, Kinematic or Static, mass > 0, non-negative damping, finite gravityScale and fixedRotation."));
                        components.Add(JsonNode.Parse(component.GetRawText())!.AsObject());
                        break;
                    case "Collider" when sceneSchema >= 2:
                        RejectUnknown(component, entityId + "#Collider",
                            ["type", "shape", "size", "center", "friction", "restitution", "isTrigger", "layer",
                             "points", "oneWay"], diagnostics);
                        var colliderShape = String(component, "shape", entityId, diagnostics);
                        var colliderSize = NumberArray(component, "size", entityId, diagnostics);
                        var colliderCenter = NumberArray(component, "center", entityId, diagnostics);
                        var friction = Number(component, "friction", entityId, diagnostics);
                        var restitution = Number(component, "restitution", entityId, diagnostics);
                        var layer = Number(component, "layer", entityId, diagnostics);
                        // Polygons and edges are 2D shapes, and only a 2D scene has
                        // one-way platforms.
                        var planarShape = colliderShape is "Polygon" or "Edge";
                        var colliderPoints = ColliderPoints(component);
                        if (planarShape && sceneDimension != "2D")
                            diagnostics.Add(Error("Scene.Component.ColliderNeeds2D", entityId,
                                $"A {colliderShape} collider is a 2D shape. Use it in a 2D scene, or use Box, Sphere or Capsule."));
                        if (colliderShape == "Polygon" && colliderPoints is not { Count: >= 3 and <= 8 })
                            diagnostics.Add(Error("Scene.Component.ColliderPointsInvalid", entityId,
                                "A Polygon collider needs 3 to 8 points, each [x, y], around a convex outline."));
                        else if (colliderShape == "Edge" && colliderPoints is not { Count: >= 2 and <= 256 })
                            diagnostics.Add(Error("Scene.Component.ColliderPointsInvalid", entityId,
                                "An Edge collider needs 2 to 256 points, each [x, y]."));
                        else if (!planarShape && colliderPoints is { Count: > 0 })
                            diagnostics.Add(Error("Scene.Component.ColliderPointsInvalid", entityId,
                                $"Only Polygon and Edge colliders have points; a {colliderShape} has a size."));
                        if (component.TryGetProperty("oneWay", out var colliderOneWay))
                        {
                            if (colliderOneWay.ValueKind is not (JsonValueKind.True or JsonValueKind.False))
                                diagnostics.Add(Error("Scene.Component.ColliderInvalid", entityId,
                                    "Collider oneWay must be true or false."));
                            else if (colliderOneWay.ValueKind == JsonValueKind.True && sceneDimension != "2D")
                                diagnostics.Add(Error("Scene.Component.ColliderNeeds2D", entityId,
                                    "One-way platforms are for 2D scenes."));
                        }
                        if (colliderShape is not ("Box" or "Sphere" or "Capsule" or "Polygon" or "Edge") ||
                            colliderSize.Count != 3 || colliderSize.Any(number => !(number > 0)) ||
                            colliderCenter.Count != 3 || !(friction >= 0) || !(restitution >= 0 && restitution <= 1) ||
                            !(layer >= 0 && layer <= 31) || System.Math.Floor(layer) != layer ||
                            !component.TryGetProperty("isTrigger", out var isTrigger) ||
                            isTrigger.ValueKind is not (JsonValueKind.True or JsonValueKind.False))
                            diagnostics.Add(Error("Scene.Component.ColliderInvalid", entityId,
                                "Collider requires Box, Sphere, Capsule, Polygon or Edge, positive size[3], center[3], friction >= 0, restitution 0..1, isTrigger and layer 0..31."));
                        components.Add(JsonNode.Parse(component.GetRawText())!.AsObject());
                        break;
                    // The cells become objects of their own; the component does not ship.
                    case "Sprite" when sceneSchema >= 2:
                        if (componentArray.EnumerateArray().Any(other =>
                                other.ValueKind == JsonValueKind.Object &&
                                other.TryGetProperty("type", out var otherType) &&
                                otherType.ValueKind == JsonValueKind.String &&
                                otherType.GetString() == "MeshRenderer"))
                        {
                            diagnostics.Add(Error("Scene.Component.SpriteAndShape", entityId,
                                "An object shows a Sprite or a Shape (MeshRenderer), not both."));
                            break;
                        }
                        if (CompileSprite(component, entityId, artifacts, assetHashes, diagnostics) is { } compiledSprite)
                        {
                            components.Add(compiledSprite.Renderer);
                            components.Add(compiledSprite.Sprite);
                        }
                        break;
                    case "Foldlight" when sceneSchema >= 3:
                        if (!foldlight)
                        {
                            diagnostics.Add(Error("Scene.Component.FoldlightDisabled", entityId,
                                "Enable Foldlight in Packages or remove the Foldlight component."));
                            break;
                        }
                        var flat = sceneDimension == "2D";
                        RejectUnknown(component, entityId + "#Foldlight",
                            flat ? ["type", "depth"] : ["type", "upright"], diagnostics);
                        if (flat ? !float.IsFinite((float)Number(component, "depth", entityId, diagnostics))
                                 : !component.TryGetProperty("upright", out var upright) ||
                                   upright.ValueKind is not (JsonValueKind.True or JsonValueKind.False))
                            diagnostics.Add(Error("Scene.Component.FoldlightInvalid", entityId,
                                flat ? "Model depth must be finite." : "Upright must be a boolean."));
                        else components.Add(JsonNode.Parse(component.GetRawText())!.AsObject());
                        break;
                    case "Camera2D" when sceneSchema >= 2:
                        if (CheckCamera2D(component, entityId, diagnostics))
                            components.Add(JsonNode.Parse(component.GetRawText())!.AsObject());
                        break;
                    case "Parallax" when sceneSchema >= 2:
                        if (CheckParallax(component, entityId, diagnostics))
                            components.Add(JsonNode.Parse(component.GetRawText())!.AsObject());
                        break;
                    case "SceneFade" when sceneSchema >= 2:
                        if (CheckSceneFade(component, entityId, diagnostics))
                            components.Add(JsonNode.Parse(component.GetRawText())!.AsObject());
                        break;
                    case "Joint2D" when sceneSchema >= 2:
                        if (sceneDimension != "2D")
                        {
                            diagnostics.Add(Error("Scene.Component.Joint2DInvalid", entityId,
                                "Joint2D works in a 2D scene."));
                            break;
                        }
                        if (++jointCount > MaxJoints2DPerEntity)
                        {
                            diagnostics.Add(Error("Scene.Component.Joint2DInvalid", entityId,
                                "An object has at most 8 Joint2D components."));
                            break;
                        }
                        if (CheckJoint2D(component, entityId, diagnostics) is { } connected)
                        {
                            components.Add(JsonNode.Parse(component.GetRawText())!.AsObject());
                            if (connected.Length != 0) jointReferences.Add((entityId, connected));
                        }
                        break;
                    case "Gravity2D" when sceneSchema >= 2:
                        if (CheckGravity2D(component, entityId, diagnostics))
                            components.Add(JsonNode.Parse(component.GetRawText())!.AsObject());
                        break;
                    case "CharacterAnimation" when sceneSchema >= 2 && sceneDimension != "2D":
                        if (CompileCharacterAnimation(component, entityId, artifacts, assetHashes, diagnostics) is { } character)
                            components.Add(character);
                        break;
                    case "SpriteAnimation" when sceneSchema >= 2:
                        if (!componentArray.EnumerateArray().Any(other =>
                                other.ValueKind == JsonValueKind.Object &&
                                other.TryGetProperty("type", out var otherType) &&
                                otherType.ValueKind == JsonValueKind.String && otherType.GetString() == "Sprite"))
                        {
                            diagnostics.Add(Error("Scene.Component.SpriteAnimationNeedsSprite", entityId,
                                "A SpriteAnimation plays on the object's Sprite; add a Sprite first."));
                            break;
                        }
                        if (CompileSpriteAnimation(component, entityId, artifacts, assetHashes, diagnostics) is { } animation)
                        {
                            components.Add(animation);
                        }
                        break;
                    case "Tilemap" when sceneSchema >= 2:
                        tileEntities.AddRange(CompileTilemap(component, entityId, sceneDimension == "2D", artifacts,
                            assetHashes, diagnostics));
                        break;
                    case "PointLight" when sceneSchema >= 2:
                    case "SpotLight" when sceneSchema >= 2:
                        var spot = type == "SpotLight";
                        RejectUnknown(component, entityId + "#" + type, spot
                            ? ["type", "color", "intensity", "range", "innerConeDegrees", "outerConeDegrees"]
                            : ["type", "color", "intensity", "range"], diagnostics);
                        var localColor = NumberArray(component, "color", entityId, diagnostics);
                        var localIntensity = Number(component, "intensity", entityId, diagnostics);
                        var range = Number(component, "range", entityId, diagnostics);
                        var inner = spot ? Number(component, "innerConeDegrees", entityId, diagnostics) : 0;
                        var outer = spot ? Number(component, "outerConeDegrees", entityId, diagnostics) : 1;
                        if (localColor.Count != 3 || localColor.Any(item => item < 0) || !(localIntensity >= 0) ||
                            !(range > 0) || !(inner >= 0) || !(outer > inner) || !(outer < 180))
                            diagnostics.Add(Error("Scene.Component.LocalLightInvalid", entityId,
                                "Point and spot lights require non-negative color[3] and intensity, range > 0, and for spots full cone angles 0 <= inner < outer < 180 degrees."));
                        components.Add(JsonNode.Parse(component.GetRawText())!.AsObject());
                        break;
                    case "ScriptEventBinding" when sceneSchema >= 2:
                        var legacyEventBinding = component.TryGetProperty("behaviorTypeId", out _);
                        RejectUnknown(component, entityId + "#ScriptEventBinding", legacyEventBinding
                            ? ["type", "eventType", "sourceEntityId", "targetEntityId",
                               "behaviorTypeId", "namedActionId"]
                            : ["type", "eventType", "sourceEntityId", "targetEntityId",
                               "behaviorModuleId", "targetAttachmentId", "namedActionId"], diagnostics);
                        var eventType = String(component, "eventType", entityId, diagnostics);
                        var sourceEntityId = String(component, "sourceEntityId", entityId, diagnostics);
                        var targetEntityId = String(component, "targetEntityId", entityId, diagnostics);
                        var eventBehaviorId = String(component,
                            legacyEventBinding ? "behaviorTypeId" : "behaviorModuleId", entityId, diagnostics);
                        var eventAttachmentId = legacyEventBinding ? "" :
                            String(component, "targetAttachmentId", entityId, diagnostics);
                        var eventActionId = String(component, "namedActionId", entityId, diagnostics);
                        if (eventType is not ("TriggerEnter" or "TriggerExit" or "FocusLost"))
                            diagnostics.Add(Error("Scene.Event.TypeUnsupported", entityId,
                                "ScriptEventBinding eventType must be TriggerEnter, TriggerExit, or FocusLost."));
                        if (!semantic.TryGetValue(eventBehaviorId, out var eventBehavior) ||
                            !eventBehavior.Actions.Contains(eventActionId))
                            diagnostics.Add(Error("Scene.Event.ActionUnresolved",
                                eventBehaviorId + "." + eventActionId,
                                "ScriptEventBinding action must be publicly invocable."));
                        eventReferences.Add((sourceEntityId, targetEntityId, entityId));
                        if (!legacyEventBinding)
                            attachmentReferences.Add((eventAttachmentId, eventBehaviorId, entityId));
                        components.Add(JsonNode.Parse(component.GetRawText())!.AsObject());
                        break;
                    default:
                        diagnostics.Add(Error("Scene.Component.Unknown", entityId, $"Unknown scene component: {type}."));
                        break;
                }
            }
            if (componentTypes.Contains("Foldlight") &&
                !componentTypes.Contains(sceneDimension == "2D" ? "MeshRenderer" : "Sprite"))
                diagnostics.Add(Error("Scene.Component.FoldlightTarget", entityId,
                    "Foldlight needs a MeshRenderer in 2D or a Sprite in 3D."));
            if (sceneSchema >= 3 && SceneObjectKinds.Contains(kind))
                RequireKindComponents(kind, entityId, componentTypes, diagnostics);
            var compiled = new JsonObject
            {
                ["components"] = new JsonArray(components.OrderBy(item => item["type"]!.GetValue<string>(), StringComparer.Ordinal)
                    .Select(item => (JsonNode)item).ToArray()),
                ["entityId"] = entityId,
                ["name"] = name,
                ["parentEntityId"] = parentId.Length == 0 ? null : parentId,
            };
            if (sceneSchema >= 3)
            {
                compiled["kind"] = kind;
                compiled["place"] = place;
            }
            entities.Add(compiled);
        }
        foreach (var tile in tileEntities)
        {
            var tileId = tile["entityId"]!.GetValue<string>();
            if (!entityIds.Add(tileId))
                diagnostics.Add(Error("Scene.Tilemap.IdTaken", tileId,
                    $"Another object already has the id '{tileId}' a tilemap cell needs."));
            else
            {
                // A cell is a part that lives where its tilemap lives.
                if (sceneSchema >= 3)
                {
                    // Merged tile collision is a plain group with a collider.
                    tile["kind"] = tileId.Contains("/collision/", StringComparison.Ordinal) ? "Group" : "Part";
                    tile["place"] = places.GetValueOrDefault(tile["parentEntityId"]!.GetValue<string>(), "World");
                }
                entities.Add(tile);
            }
        }
        foreach (var parent in parents.Where(item => !entityIds.Contains(item.Value)))
            diagnostics.Add(Error("Scene.Entity.ParentMissing", parent.Key, $"Parent entity '{parent.Value}' does not exist."));
        // A child lives where its parent lives: the server keeps a stored
        // object whole, and a player gets the whole template.
        foreach (var parent in parents.Where(item => sceneSchema >= 3 &&
                     places.TryGetValue(item.Key, out var childPlace) &&
                     places.TryGetValue(item.Value, out var parentPlace) && childPlace != parentPlace))
            diagnostics.Add(Error("Scene.Entity.PlaceMismatch", parent.Key,
                $"An object must live in the same place as its parent '{parent.Value}'."));
        foreach (var (owner, connected) in jointReferences.Where(item => !entityIds.Contains(item.Connected)))
            diagnostics.Add(Error("Scene.Component.Joint2DTargetMissing", owner,
                $"A Joint2D's connected object '{connected}' does not exist."));
        foreach (var referenceValue in eventReferences)
        {
            if (!entityIds.Contains(referenceValue.Source))
                diagnostics.Add(Error("Scene.Event.SourceMissing", referenceValue.Subject,
                    $"Event source entity '{referenceValue.Source}' does not exist."));
            if (!entityIds.Contains(referenceValue.Target))
                diagnostics.Add(Error("Scene.Event.TargetMissing", referenceValue.Subject,
                    $"Event target entity '{referenceValue.Target}' does not exist."));
        }
        foreach (var referenceValue in attachmentReferences)
            if (!attachmentIds.TryGetValue(referenceValue.Attachment, out var moduleId) ||
                moduleId != referenceValue.Module)
                diagnostics.Add(Error("Scene.Binding.AttachmentUnresolved", referenceValue.Subject,
                    $"Binding target attachment '{referenceValue.Attachment}' does not own module '{referenceValue.Module}'."));
        foreach (var entityId in entityIds)
        {
            var visited = new HashSet<string>(StringComparer.Ordinal);
            var cursor = entityId;
            while (parents.TryGetValue(cursor, out cursor!))
            {
                if (!visited.Add(cursor))
                {
                    diagnostics.Add(Error("Scene.Entity.ParentCycle", entityId, "Scene parent hierarchy contains a cycle."));
                    break;
                }
            }
        }
        if (diagnostics.Count(item => item.Severity == "Error") > errorCount)
        {
            return;
        }
        var payload = new JsonObject
        {
            ["entities"] = new JsonArray(entities.OrderBy(item => item["entityId"]!.GetValue<string>(), StringComparer.Ordinal)
                .Select(item => (JsonNode)item).ToArray()),
            ["sceneId"] = sceneId,
            ["schemaVersion"] = sceneSchema,
        };
        if (sceneSchema >= 3) payload["dimension"] = sceneDimension;
        AddArtifact(Artifact(sceneId, "runtime.scene", CanonicalJson.HashFile(path), payload, null, []), artifacts, null);
    }

    private static IReadOnlyDictionary<string, SemanticBehavior> LoadSemanticEvidence(string currentManifestPath,
        ProjectLoadResult load, List<SagaProjectKit.Core.ProjectDiagnostic> diagnostics)
    {
        var result = new Dictionary<string, SemanticBehavior>(StringComparer.Ordinal);
        if (string.IsNullOrWhiteSpace(currentManifestPath) || !File.Exists(currentManifestPath))
        {
            diagnostics.Add(Error("Scene.Script.SemanticEvidenceMissing", currentManifestPath,
                "Scene compilation requires a verified SagaScript current manifest."));
            return result;
        }
        try
        {
            using var current = JsonDocument.Parse(File.ReadAllBytes(currentManifestPath));
            var root = current.RootElement;
            if (root.GetProperty("projectId").GetString() != load.Manifest!.ProjectId ||
                root.GetProperty("projectHash").GetString() != load.ProjectHash)
                throw new InvalidOperationException("SagaScript manifest project identity/hash does not match the scene project.");
            var outputRoot = Directory.GetParent(Path.GetDirectoryName(Path.GetFullPath(currentManifestPath))!)!.FullName;
            var artifactRecords = root.GetProperty("artifacts").EnumerateArray().ToDictionary(
                item => item.GetProperty("artifactId").GetString() ?? "", item => item, StringComparer.Ordinal);
            JsonDocument Read(string id)
            {
                if (!artifactRecords.TryGetValue(id, out var record)) throw new InvalidOperationException($"Missing SagaScript artifact '{id}'.");
                var objectPath = record.GetProperty("objectPath").GetString() ?? "";
                if (!ProjectLoader.IsProjectRelative(objectPath)) throw new InvalidOperationException("Unsafe SagaScript object path.");
                var full = Path.Combine(outputRoot, objectPath);
                if (CanonicalJson.HashFile(full) != record.GetProperty("artifactHash").GetString())
                    throw new InvalidOperationException($"SagaScript artifact hash mismatch for '{id}'.");
                var bytes = File.ReadAllBytes(full);
                var node = JsonNode.Parse(bytes)?.AsObject()
                    ?? throw new InvalidOperationException($"SagaScript artifact '{id}' is not an object.");
                var embeddedContentHash = node["contentHash"]?.GetValue<string>() ?? "";
                node.Remove("contentHash");
                if (embeddedContentHash != record.GetProperty("contentHash").GetString() ||
                    embeddedContentHash != CanonicalJson.Hash(CanonicalJson.Serialize(node)))
                    throw new InvalidOperationException($"SagaScript content hash mismatch for '{id}'.");
                return JsonDocument.Parse(bytes);
            }
            using var behaviorManifest = Read("scripts.behaviors");
            using var actionManifest = Read("scripts.named-actions");
            using var capabilityManifest = Read("scripts.capabilities");
            using var assemblyManifest = Read("scripts.assembly-manifest");
            var actionRecords = actionManifest.RootElement.GetProperty("actions").EnumerateArray().ToArray();
            if (actionRecords.GroupBy(item => item.GetProperty("actionId").GetString() ?? "", StringComparer.Ordinal)
                .Any(group => group.Count() > 1))
                throw new InvalidOperationException("SagaScript semantic evidence contains duplicate named-action identities.");
            var actions = actionRecords
                .GroupBy(item => item.GetProperty("behaviorId").GetString() ?? "", StringComparer.Ordinal)
                .ToDictionary(group => group.Key,
                    group => (IReadOnlySet<string>)group.Select(item =>
                    {
                        if (!item.GetProperty("publiclyInvocable").GetBoolean() ||
                            item.GetProperty("attributeTypeId").GetString() != "SagaEngine.Scripting.SagaActionAttribute")
                            throw new InvalidOperationException("Named action is not publicly invocable through SagaActionAttribute.");
                        return item.GetProperty("actionId").GetString() ?? "";
                    })
                        .ToHashSet(StringComparer.Ordinal), StringComparer.Ordinal);
            var allCapabilities = capabilityManifest.RootElement.GetProperty("capabilities").EnumerateArray()
                .Select(item => item.GetString() ?? "").ToHashSet(StringComparer.Ordinal);
            var scriptArtifactId = assemblyManifest.RootElement.GetProperty("assemblyId").GetString() ?? "";
            foreach (var behavior in behaviorManifest.RootElement.GetProperty("behaviors").EnumerateArray())
            {
                var id = behavior.GetProperty("behaviorId").GetString() ?? "";
                var moduleId = behavior.TryGetProperty("behaviorModuleId", out var moduleValue)
                    ? moduleValue.GetString() ?? "" : "";
                var sourceSymbolId = behavior.TryGetProperty("sourceSymbolId", out var symbolValue)
                    ? symbolValue.GetString() ?? "" : behavior.GetProperty("declaringType").GetString() ?? "";
                var behaviorCapabilities = behavior.GetProperty("capabilities").EnumerateArray()
                    .Select(item => item.GetString() ?? "").ToHashSet(StringComparer.Ordinal);
                if (behaviorCapabilities.Any(item => !allCapabilities.Contains(item)))
                    throw new InvalidOperationException($"Behavior capability manifest mismatch for '{id}'.");
                var canonicalId = moduleId.Length > 0 ? moduleId : id;
                if (!result.TryAdd(canonicalId, new SemanticBehavior(moduleId, sourceSymbolId,
                    behavior.GetProperty("sourceFile").GetString() ?? "",
                    behavior.GetProperty("sourceHash").GetString() ?? "",
                    actions.GetValueOrDefault(id) ?? new HashSet<string>(StringComparer.Ordinal),
                    behaviorCapabilities, scriptArtifactId)))
                    diagnostics.Add(Error("Scene.Script.BehaviorDuplicate", id,
                        "SagaScript semantic evidence contains duplicate behavior identities."));
            }
        }
        catch (Exception exception) when (exception is IOException or JsonException or InvalidOperationException or KeyNotFoundException)
        {
            diagnostics.Add(Error("Scene.Script.SemanticEvidenceInvalid", currentManifestPath, exception.Message));
        }
        return result;
    }

    private static bool ValidAxisProcessor(JsonElement settings, bool vector)
    {
        if (settings.ValueKind != JsonValueKind.Object) return false;
        float deadZone = 0.15f, saturation = 1, exponent = 1;
        foreach (var item in settings.EnumerateObject())
        {
            if (item.Name == "invertX" || (vector && item.Name == "invertY"))
            {
                if (item.Value.ValueKind is not (JsonValueKind.True or JsonValueKind.False)) return false;
                continue;
            }
            if (item.Value.ValueKind != JsonValueKind.Number || !item.Value.TryGetSingle(out var number))
                return false;
            switch (item.Name)
            {
                case "deadZone": deadZone = number; break;
                case "saturation": saturation = number; break;
                case "exponent": exponent = number; break;
                default: return false;
            }
        }
        return deadZone >= 0 && deadZone < saturation && saturation <= 1 && exponent is >= 0.1f and <= 8;
    }

    private static JsonArray CompileInteractions(JsonElement source, string path,
        List<JsonObject> actions, HashSet<string> ids, List<SagaProjectKit.Core.ProjectDiagnostic> diagnostics)
    {
        var compiled = new JsonArray();
        if (!source.TryGetProperty("interactions", out var rules)) return compiled;
        if (rules.ValueKind != JsonValueKind.Array)
        {
            diagnostics.Add(Error("Input.Interaction.Invalid", path, "Expected an array of input interactions."));
            return compiled;
        }
        var buttons = actions.Where(a => a["valueType"] is null && a["bindings"]!.AsArray().Count != 0)
            .Select(a => a["actionId"]!.GetValue<string>()).ToHashSet(StringComparer.Ordinal);
        foreach (var rule in rules.EnumerateArray())
        {
            RejectUnknown(rule, path, ["actionId", "type", "inputs", "durationMs", "windowMs"], diagnostics);
            if (rule.ValueKind != JsonValueKind.Object) continue;
            var id = String(rule, "actionId", path, diagnostics);
            var type = String(rule, "type", path, diagnostics);
            if (!ids.Add(id))
                diagnostics.Add(Error("Input.Interaction.DuplicateId", path, $"Duplicate action id '{id}'."));
            if (!rule.TryGetProperty("inputs", out var inputs) || inputs.ValueKind != JsonValueKind.Array)
            {
                diagnostics.Add(Error("Input.Interaction.InputsMissing", path, $"Expected a button list for '{id}'."));
                continue;
            }
            var count = inputs.GetArrayLength();
            bool Time(string key, bool required) =>
                rule.TryGetProperty(key, out var value)
                    ? required && value.ValueKind == JsonValueKind.Number &&
                        value.TryGetInt32(out var n) && n is > 0 and <= 60000
                    : !required;
            var valid = type switch
            {
                "Tap" or "Hold" => count == 1 && Time("durationMs", true) && Time("windowMs", false),
                "DoubleTap" => count == 1 && Time("durationMs", true) && Time("windowMs", true),
                "Chord" => count is >= 2 and <= 16 && Time("durationMs", false) && Time("windowMs", false),
                "Combo" => count is >= 2 and <= 16 && Time("durationMs", false) && Time("windowMs", true),
                _ => false,
            };
            if (!valid)
            {
                diagnostics.Add(Error("Input.Interaction.Invalid", path,
                    $"Invalid type, button count or timing for '{id}'. Times must be integers from 1 to 60000 ms."));
                continue;
            }
            var seen = new HashSet<string>(StringComparer.Ordinal);
            foreach (var input in inputs.EnumerateArray())
            {
                if (input.ValueKind != JsonValueKind.String || !buttons.Contains(input.GetString()!) ||
                    (type == "Chord" && !seen.Add(input.GetString()!)))
                    diagnostics.Add(Error("Input.Interaction.InvalidSource", path,
                        $"'{id}' must reference bound buttons. Chord members must be distinct."));
            }
            // Preserve author order for simultaneous interactions and repeated combo steps.
            compiled.Add(JsonNode.Parse(rule.GetRawText()));
        }
        return compiled;
    }

    private static void CompileInput(string root, SagaProjectKit.Core.ProjectReference reference,
        List<(JsonObject Document, ContentCompileArtifact Entry)> artifacts,
        List<SagaProjectKit.Core.ProjectDiagnostic> diagnostics)
    {
        var path = Path.Combine(root, reference.Path);
        using var source = Parse(path, "Input.Source.ParseFailed", diagnostics);
        if (source is null)
        {
            return;
        }
        var value = source.RootElement;
        RejectUnknown(value, path, ["schemaVersion", "inputMapId", "actions", "contexts", "interactions"], diagnostics);
        RequireSchemaOne(value, path, diagnostics);
        var mapId = String(value, "inputMapId", path, diagnostics);
        if (mapId != reference.Id)
        {
            diagnostics.Add(Error("Input.Source.IdMismatch", path, "Input map id must match its project reference id."));
        }
        var actions = new List<JsonObject>();
        var actionIds = new HashSet<string>(StringComparer.Ordinal);
        var physicalBindings = new HashSet<(string Context, string Device, string Control)>();
        var contexts = new JsonArray();
        var contextIds = new HashSet<string>(StringComparer.Ordinal);
        if (value.TryGetProperty("contexts", out var contextArray))
        {
            if (contextArray.ValueKind != JsonValueKind.Array)
            {
                diagnostics.Add(Error("Input.Context.Invalid", path, "Expected an array of input contexts."));
                return;
            }
            foreach (var context in contextArray.EnumerateArray())
            {
                if (context.ValueKind != JsonValueKind.Object)
                {
                    diagnostics.Add(Error("Input.Context.Invalid", path, "Expected an input context object."));
                    continue;
                }
                RejectUnknown(context, path, ["contextId", "priority", "enabled", "exclusive"], diagnostics);
                var id = String(context, "contextId", path, diagnostics);
                if (!Regex.IsMatch(id, @"\A[A-Za-z_][A-Za-z0-9_.-]{0,63}\z") ||
                    !contextIds.Add(id) || !context.TryGetProperty("priority", out var rank) ||
                    rank.ValueKind != JsonValueKind.Number || !rank.TryGetInt32(out var priority) ||
                    !context.TryGetProperty("enabled", out var enabled) ||
                    enabled.ValueKind is not (JsonValueKind.True or JsonValueKind.False) ||
                    !context.TryGetProperty("exclusive", out var exclusive) ||
                    exclusive.ValueKind is not (JsonValueKind.True or JsonValueKind.False))
                {
                    diagnostics.Add(Error("Input.Context.Invalid", path,
                        "Each context needs a unique id, integer priority and boolean enabled and exclusive flags."));
                    continue;
                }
                // Declaration order breaks priority ties for initially active contexts.
                contexts.Add(new JsonObject
                {
                    ["contextId"] = id, ["priority"] = priority,
                    ["enabled"] = enabled.GetBoolean(), ["exclusive"] = exclusive.GetBoolean(),
                });
            }
        }
        if (!value.TryGetProperty("actions", out var actionArray) || actionArray.ValueKind != JsonValueKind.Array)
        {
            diagnostics.Add(Error("Input.Source.ActionsMissing", path, "Input actions must be an array."));
            return;
        }
        foreach (var action in actionArray.EnumerateArray())
        {
            RejectUnknown(action, path + "#action", ["actionId", "displayName", "runtimeRole", "bindings",
                "context", "consumeInput", "valueType"], diagnostics);
            var valueType = action.TryGetProperty("valueType", out _)
                ? String(action, "valueType", path, diagnostics) : "Button";
            if (valueType is not ("Button" or "Axis1D" or "Axis2D"))
                diagnostics.Add(Error("Input.Action.ValueTypeInvalid", path, "Expected Button, Axis1D or Axis2D."));
            var contextId = action.TryGetProperty("context", out _)
                ? String(action, "context", path, diagnostics) : "";
            if (action.TryGetProperty("context", out _) && !contextIds.Contains(contextId))
                diagnostics.Add(Error("Input.Context.Unknown", path, $"Unknown input context: {contextId}."));
            bool consume = true;
            if (action.TryGetProperty("consumeInput", out var consumeValue))
            {
                if (consumeValue.ValueKind is JsonValueKind.True or JsonValueKind.False)
                    consume = consumeValue.GetBoolean();
                else diagnostics.Add(Error("Input.Binding.InvalidConsumption", path, "consumeInput must be boolean."));
            }
            var actionId = String(action, "actionId", path, diagnostics);
            if (!actionIds.Add(actionId))
                diagnostics.Add(Error("Input.Action.DuplicateId", actionId, "Input action identities must be unique."));
            var displayName = String(action, "displayName", path, diagnostics);
            var role = String(action, "runtimeRole", path, diagnostics);
            if (role is not ("Gameplay" or "UI"))
            {
                diagnostics.Add(Error("Input.Action.RuntimeRoleUnknown", actionId, "Runtime role must be Gameplay or UI."));
            }
            var bindings = new List<JsonObject>();
            if (!action.TryGetProperty("bindings", out var bindingArray) || bindingArray.ValueKind != JsonValueKind.Array)
            {
                diagnostics.Add(Error("Input.Action.BindingsMissing", actionId, "Input action bindings must be an array."));
                continue;
            }
            foreach (var binding in bindingArray.EnumerateArray())
            {
                RejectUnknown(binding, actionId + "#binding",
                    ["device", "control", "displayName", "direction", "processor"], diagnostics);
                var device = String(binding, "device", actionId, diagnostics);
                var control = String(binding, "control", actionId, diagnostics);
                var physicalName = String(binding, "displayName", actionId, diagnostics);
                string[] slots = control switch
                {
                    "LeftStick" => ["LeftX", "LeftY"],
                    "RightStick" => ["RightX", "RightY"],
                    _ => [control],
                };
                foreach (var slot in slots)
                    if (!physicalBindings.Add((contextId, device, slot)))
                        diagnostics.Add(Error("Input.Binding.DuplicatePhysical", device + " " + slot,
                            "A physical binding may map to only one logical action per context."));
                var analog = device == "Gamepad" && (valueType switch
                {
                    "Axis1D" => control is "LeftX" or "LeftY" or "RightX" or "RightY" or "LeftTrigger" or "RightTrigger",
                    "Axis2D" => control is "LeftStick" or "RightStick",
                    _ => false,
                }) || device == "Touch" && (valueType switch
                {
                    "Axis1D" => control is "Pinch" or "Rotate",
                    "Axis2D" => control is "Drag" or "Pan",
                    _ => false,
                }) || device == "Mouse" && (valueType switch
                {
                    // How far the mouse moved or scrolled this frame.
                    "Axis1D" => control == "Wheel",
                    "Axis2D" => control == "Motion",
                    _ => false,
                });
                var hasDirection = binding.TryGetProperty("direction", out _);
                var direction = hasDirection ? String(binding, "direction", path, diagnostics) : "";
                if (analog || valueType == "Button" ? hasDirection :
                    !(direction is "NegativeX" or "PositiveX" ||
                      (valueType == "Axis2D" && direction is "NegativeY" or "PositiveY")))
                    diagnostics.Add(Error("Input.Binding.DirectionInvalid", path, "Only digital axis bindings require a matching direction."));
                bool? supported = device switch
                {
                    "Keyboard" => Regex.IsMatch(control,
                        @"\A(?:[A-Z0-9]|Enter|Space|Escape|Tab|Backspace|Up|Down|Left|Right)\z"),
                    "Touch" => control is "Contact" or "Tap" or "DoubleTap" or "LongPress"
                        or "SwipeLeft" or "SwipeRight" or "SwipeUp" or "SwipeDown",
                    "Mouse" => control is "Left" or "Right" or "Middle" or "X1" or "X2",
                    "Gamepad" => control is "South" or "North" or "East" or "West" or "Start" or "Select"
                        or "LeftBumper" or "RightBumper" or "LeftThumb" or "RightThumb"
                        or "DPadUp" or "DPadDown" or "DPadLeft" or "DPadRight",
                    _ => null,
                };
                if (supported is null)
                    diagnostics.Add(Error("Input.Binding.DeviceUnknown", actionId, $"Unknown input device: {device}."));
                else if (!supported.Value && !analog)
                    diagnostics.Add(Error("Input.Binding.ControlUnknown", actionId, $"Unknown {device} control: {control}."));
                if (physicalName != $"{device} {control}")
                {
                    diagnostics.Add(Error("Input.Binding.DisplayNameMismatch", actionId,
                        "Physical input display name must be '<Device> <Control>'."));
                }
                bindings.Add(new JsonObject
                {
                    ["control"] = control,
                    ["device"] = device,
                    ["displayLabel"] = control,
                    ["displayName"] = physicalName,
                });
                if (hasDirection) bindings[^1]["direction"] = direction;
                if (binding.TryGetProperty("processor", out var settings))
                {
                    if (!analog || !ValidAxisProcessor(settings, valueType == "Axis2D"))
                        diagnostics.Add(Error("Input.Binding.ProcessorInvalid", path, "Invalid analog processing parameters."));
                    else bindings[^1]["processor"] = JsonNode.Parse(settings.GetRawText());
                }
            }
            if (valueType != "Button" && bindings.Count == 0)
                diagnostics.Add(Error("Input.Binding.Missing", path, "Axis has no bindings."));
            actions.Add(new JsonObject
            {
                ["actionId"] = actionId,
                ["bindings"] = new JsonArray(bindings
                    .OrderBy(item => item["device"]!.GetValue<string>() == "Keyboard" ? 0 : 1)
                    .ThenBy(item => item["device"]!.GetValue<string>(), StringComparer.Ordinal)
                    .ThenBy(item => item["control"]!.GetValue<string>(), StringComparer.Ordinal).Select(item => (JsonNode)item).ToArray()),
                ["displayName"] = displayName,
                ["runtimeRole"] = role,
            });
            if (contextId.Length > 0) actions[^1]["context"] = contextId;
            if (!consume) actions[^1]["consumeInput"] = false;
            if (valueType != "Button") actions[^1]["valueType"] = valueType;
        }
        var interactions = CompileInteractions(value, path, actions, actionIds, diagnostics);
        if (diagnostics.Any(item => item.Severity == "Error" && item.Path.StartsWith(path, StringComparison.Ordinal)))
        {
            return;
        }
        var payload = new JsonObject
        {
            ["actions"] = new JsonArray(actions.OrderBy(item => item["actionId"]!.GetValue<string>(), StringComparer.Ordinal)
                .Select(item => (JsonNode)item).ToArray()),
            ["inputMapId"] = mapId,
        };
        if (contexts.Count > 0) payload["contexts"] = contexts;
        if (interactions.Count > 0) payload["interactions"] = interactions;
        AddArtifact(Artifact(mapId, "runtime.input-map", CanonicalJson.HashFile(path), payload, null, []), artifacts, null);
    }

    private static JsonObject Artifact(string id, string type, string sourceHash, JsonObject payload,
        JsonObject? provenance, IReadOnlyList<string> dependencies)
    {
        var contentHash = CanonicalJson.Hash(CanonicalJson.Serialize(payload));
        return new JsonObject
        {
            ["artifactId"] = id,
            ["artifactType"] = type,
            ["contentHash"] = contentHash,
            ["cooker"] = new JsonObject { ["name"] = "sagapack", ["version"] = ToolVersion },
            ["dependencies"] = new JsonArray(dependencies.OrderBy(item => item, StringComparer.Ordinal)
                .Select(item => JsonValue.Create(item)).ToArray()),
            ["payload"] = payload,
            ["provenance"] = provenance,
            ["schemaVersion"] = 1,
            ["sourceHash"] = sourceHash,
        };
    }

    private static void AddArtifact(JsonObject document,
        List<(JsonObject Document, ContentCompileArtifact Entry)> artifacts,
        Dictionary<string, string>? hashes)
    {
        var entry = new ContentCompileArtifact
        {
            ArtifactId = document["artifactId"]!.GetValue<string>(),
            ArtifactType = document["artifactType"]!.GetValue<string>(),
            ContentHash = document["contentHash"]!.GetValue<string>(),
            SourceHash = document["sourceHash"]!.GetValue<string>(),
        };
        artifacts.Add((document, entry));
        hashes?.Add(entry.ArtifactId, entry.ContentHash);
    }

    private static JsonObject BuildMeshPayload(string shape, IReadOnlyList<double> dimensions)
    {
        if (shape == "plane")
        {
            var x = dimensions[0] / 2.0;
            var z = dimensions[1] / 2.0;
            // Wound like the box faces, so the top side faces up and is not culled.
            return Mesh(shape, [[-x, 0, -z], [x, 0, -z], [x, 0, z], [-x, 0, z]], [0, 2, 1, 0, 3, 2]);
        }
        var hx = dimensions[0] / 2.0;
        var hy = dimensions[1] / 2.0;
        var hz = dimensions[2] / 2.0;
        return Mesh(shape,
            [[-hx, -hy, -hz], [hx, -hy, -hz], [hx, hy, -hz], [-hx, hy, -hz],
             [-hx, -hy, hz], [hx, -hy, hz], [hx, hy, hz], [-hx, hy, hz]],
            [0, 2, 1, 0, 3, 2, 4, 5, 6, 4, 6, 7, 0, 1, 5, 0, 5, 4,
             3, 7, 6, 3, 6, 2, 0, 4, 7, 0, 7, 3, 1, 2, 6, 1, 6, 5]);
    }

    private static JsonObject Mesh(string shape, IReadOnlyList<double[]> vertices, IReadOnlyList<int> indices) => new()
    {
        ["indices"] = new JsonArray(indices.Select(item => JsonValue.Create(item)).ToArray()),
        ["primitive"] = shape,
        ["vertices"] = new JsonArray(vertices.Select(vertex =>
            (JsonNode)new JsonArray(vertex.Select(item => JsonValue.Create(item)).ToArray())).ToArray()),
    };

    private static JsonDocument? Parse(string path, string code,
        List<SagaProjectKit.Core.ProjectDiagnostic> diagnostics)
    {
        try
        {
            return JsonDocument.Parse(File.ReadAllBytes(path));
        }
        catch (Exception exception) when (exception is IOException or JsonException)
        {
            diagnostics.Add(Error(code, path, exception.Message));
            return null;
        }
    }

    private static void RejectUnknown(JsonElement value, string path, IReadOnlyList<string> allowed,
        List<SagaProjectKit.Core.ProjectDiagnostic> diagnostics)
    {
        if (value.ValueKind != JsonValueKind.Object)
        {
            diagnostics.Add(Error("Content.Schema.ObjectRequired", path, "Expected a JSON object."));
            return;
        }
        foreach (var property in value.EnumerateObject().Where(property => !allowed.Contains(property.Name, StringComparer.Ordinal)))
        {
            diagnostics.Add(Error("Content.Schema.UnknownField", path + "#" + property.Name,
                $"Unknown field: {property.Name}."));
        }
    }

    private static void RequireSchemaOne(JsonElement value, string path,
        List<SagaProjectKit.Core.ProjectDiagnostic> diagnostics)
    {
        if (!value.TryGetProperty("schemaVersion", out var schema) || !schema.TryGetInt32(out var number) || number != 1)
        {
            diagnostics.Add(Error("Content.Schema.VersionUnsupported", path, "schemaVersion must be 1."));
        }
    }

    private static int RequireSceneSchema(JsonElement value, string path,
        List<SagaProjectKit.Core.ProjectDiagnostic> diagnostics)
    {
        if (!value.TryGetProperty("schemaVersion", out var schema) ||
            !schema.TryGetInt32(out var number) || number is not (1 or 2 or 3))
        {
            diagnostics.Add(Error("Content.Schema.VersionUnsupported", path,
                "scene schemaVersion must be 1, 2 or 3."));
            return 0;
        }
        return number;
    }

    /// What a scene object is (schema 3). The kind brings the components
    /// that make it that thing; an object may hold more than those.
    internal static readonly IReadOnlyList<string> SceneObjectKinds =
    [
        "Group", "Part", "Sprite", "PhysicsBody", "Character", "PlayerStart",
        "TriggerZone", "Camera", "Light", "Tilemap",
    ];

    /// Where an object lives (schema 3). World objects are in play for
    /// everyone. ServerStorage objects wait on the server, out of play,
    /// until a script copies them into the world. A PlayerTemplate object
    /// is copied for every player who joins and belongs to that player.
    internal static readonly IReadOnlyList<string> ScenePlaces = ["World", "ServerStorage", "PlayerTemplate"];

    private static void RequireKindComponents(string kind, string entityId, IReadOnlySet<string> types,
        List<SagaProjectKit.Core.ProjectDiagnostic> diagnostics)
    {
        string? missing = kind switch
        {
            "Part" when !types.Contains("MeshRenderer") => "a Shape (MeshRenderer)",
            "Sprite" when !types.Contains("Sprite") => "a Sprite",
            "PhysicsBody" when !types.Contains("RigidBody") || !types.Contains("Collider") =>
                "a RigidBody and a Collider",
            "Character" when !types.Contains("Collider") => "a Collider",
            "TriggerZone" when !types.Contains("TriggerVolume") => "a TriggerVolume",
            "Camera" when !types.Contains("Camera") => "a Camera",
            "Light" when !types.Contains("DirectionalLight") && !types.Contains("PointLight") &&
                         !types.Contains("SpotLight") => "a DirectionalLight, PointLight or SpotLight",
            "Tilemap" when !types.Contains("Tilemap") => "a Tilemap",
            _ => null,
        };
        if (missing is not null)
            diagnostics.Add(Error("Scene.Entity.KindIncomplete", entityId,
                $"A {kind} object needs {missing}."));
    }

    private static string String(JsonElement value, string name, string path,
        List<SagaProjectKit.Core.ProjectDiagnostic> diagnostics)
    {
        if (!value.TryGetProperty(name, out var property) || property.ValueKind != JsonValueKind.String ||
            string.IsNullOrWhiteSpace(property.GetString()))
        {
            diagnostics.Add(Error("Content.Schema.StringRequired", path + "#" + name,
                $"{name} must be a non-empty string."));
            return "";
        }
        return property.GetString()!;
    }

    private static IReadOnlyList<double> NumberArray(JsonElement value, string name, string path,
        List<SagaProjectKit.Core.ProjectDiagnostic> diagnostics)
    {
        if (!value.TryGetProperty(name, out var property) || property.ValueKind != JsonValueKind.Array)
        {
            diagnostics.Add(Error("Content.Schema.NumberArrayRequired", path + "#" + name,
                $"{name} must be a number array."));
            return [];
        }
        var result = new List<double>();
        foreach (var item in property.EnumerateArray())
        {
            if (item.ValueKind != JsonValueKind.Number || !item.TryGetDouble(out var number) || !double.IsFinite(number))
            {
                diagnostics.Add(Error("Content.Schema.NumberArrayRequired", path + "#" + name,
                    $"{name} must contain only numbers."));
                return [];
            }
            result.Add(number);
        }
        return result;
    }

    /// A Polygon's or Edge's points, each [x, y]; empty when the collider has
    /// none, null when they are malformed.
    private static List<double[]>? ColliderPoints(JsonElement component)
    {
        var points = new List<double[]>();
        if (!component.TryGetProperty("points", out var array)) return points;
        if (array.ValueKind != JsonValueKind.Array) return null;
        foreach (var point in array.EnumerateArray())
        {
            if (point.ValueKind != JsonValueKind.Array || point.GetArrayLength() != 2) return null;
            var x = point[0];
            var y = point[1];
            if (x.ValueKind != JsonValueKind.Number || y.ValueKind != JsonValueKind.Number ||
                !double.IsFinite(x.GetDouble()) || !double.IsFinite(y.GetDouble()))
                return null;
            points.Add([x.GetDouble(), y.GetDouble()]);
        }
        return points;
    }

    private static double Number(JsonElement value, string name, string path,
        List<SagaProjectKit.Core.ProjectDiagnostic> diagnostics)
    {
        if (!value.TryGetProperty(name, out var property) || property.ValueKind != JsonValueKind.Number ||
            !property.TryGetDouble(out var number) || !double.IsFinite(number))
        {
            diagnostics.Add(Error("Content.Schema.FiniteNumberRequired", path + "#" + name,
                $"{name} must be a finite number."));
            return double.NaN;
        }
        return number;
    }

    /// An optional number from 0 to 1, such as a surface's roughness. Null when absent.
    private static double? OptionalUnitNumber(JsonElement value, string name, string path,
        List<SagaProjectKit.Core.ProjectDiagnostic> diagnostics)
    {
        if (!value.TryGetProperty(name, out _))
        {
            return null;
        }
        var number = Number(value, name, path, diagnostics);
        if (double.IsNaN(number))
        {
            return null;
        }
        if (number < 0 || number > 1)
        {
            diagnostics.Add(Error("Asset.Source.MaterialSurfaceInvalid", path + "#" + name,
                $"{name} must be a number from 0 to 1."));
            return null;
        }
        return number;
    }

    private static IReadOnlyList<string> StringArray(JsonElement value, string name, string path,
        List<SagaProjectKit.Core.ProjectDiagnostic> diagnostics)
    {
        if (!value.TryGetProperty(name, out var property) || property.ValueKind != JsonValueKind.Array)
        {
            diagnostics.Add(Error("Content.Schema.StringArrayRequired", path + "#" + name,
                $"{name} must be a string array."));
            return [];
        }
        var result = new List<string>();
        foreach (var item in property.EnumerateArray())
        {
            if (item.ValueKind != JsonValueKind.String || string.IsNullOrWhiteSpace(item.GetString()))
            {
                diagnostics.Add(Error("Content.Schema.StringArrayRequired", path + "#" + name,
                    $"{name} must contain non-empty strings."));
                return [];
            }
            result.Add(item.GetString()!);
        }
        if (result.Distinct(StringComparer.Ordinal).Count() != result.Count)
            diagnostics.Add(Error("Content.Schema.StringArrayDuplicate", path + "#" + name,
                $"{name} must not contain duplicate identities."));
        return result;
    }

    private static ContentCompileResult Failure(string domain, ProjectLoadResult load,
        IReadOnlyList<SagaProjectKit.Core.ProjectDiagnostic> diagnostics) => new()
    {
        Command = "compile-" + domain,
        Status = "Failed",
        ProjectId = load.Manifest?.ProjectId ?? "",
        ProjectHash = load.ProjectHash,
        Diagnostics = diagnostics,
    };

    private static List<SagaProjectKit.Core.ProjectDiagnostic> Sort(
        IEnumerable<SagaProjectKit.Core.ProjectDiagnostic> diagnostics) => diagnostics
        .OrderByDescending(item => item.Severity == "Error")
        .ThenBy(item => item.Code, StringComparer.Ordinal)
        .ThenBy(item => item.Path, StringComparer.Ordinal)
        .ThenBy(item => item.Message, StringComparer.Ordinal).ToList();

    private static SagaProjectKit.Core.ProjectDiagnostic Warning(string code, string path, string message) => new()
    {
        Severity = "Warning",
        Code = code,
        Path = path.Replace('\\', '/'),
        Message = message,
    };

    private static SagaProjectKit.Core.ProjectDiagnostic Error(string code, string path, string message) => new()
    {
        Code = code,
        Path = path.Replace('\\', '/'),
        Message = message,
    };
}
