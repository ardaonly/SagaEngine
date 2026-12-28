// SPDX-License-Identifier: MPL-2.0

using System.Text.Json;
using System.Text.Json.Nodes;
using SagaProjectKit.Core;

namespace SagaPackager;

internal static partial class ContentCompiler
{
    /// Pictures that come with the engine, for a 2D scene to use before it has
    /// its own: a white square and a white circle, one meter across, tinted
    /// by the Sprite that shows them. Each gives "<id>.mesh" and "<id>.material".
    private sealed record BuiltinSprite(string AssetId, bool Round);

    private static readonly BuiltinSprite[] BuiltinSprites =
    [
        new(BuiltinPrimitivePrefix + "sprite-square", false),
        new(BuiltinPrimitivePrefix + "sprite-circle", true),
    ];

    private const int BuiltinSpritePixels = 128;

    /// A quad facing +Z on the X/Y plane, `width` by `height`, its pivot at
    /// the origin. The top of the picture is v = 0.
    internal static JsonObject SpriteQuadPayload(double width, double height, double pivotX, double pivotY)
    {
        var left = -pivotX * width;
        var bottom = -pivotY * height;
        var right = left + width;
        var top = bottom + height;
        var writer = new TriangleWriter(4, 2);
        writer.Vertex(left, bottom, 0, 0, 0, 1, 0, 1);
        writer.Vertex(right, bottom, 0, 0, 0, 1, 1, 1);
        writer.Vertex(right, top, 0, 0, 0, 1, 1, 0);
        writer.Vertex(left, top, 0, 0, 0, 1, 0, 0);
        writer.Quad(0);
        return writer.Finish();
    }

    /// White pixels; a round picture fades out over one pixel at its edge.
    private static string BuiltinSpritePixelsRgba8(bool round)
    {
        const int size = BuiltinSpritePixels;
        var pixels = new byte[size * size * 4];
        var radius = size / 2.0;
        for (var y = 0; y < size; ++y)
        {
            for (var x = 0; x < size; ++x)
            {
                var alpha = 1.0;
                if (round)
                {
                    var dx = x + 0.5 - radius;
                    var dy = y + 0.5 - radius;
                    alpha = Math.Clamp(radius - Math.Sqrt(dx * dx + dy * dy), 0.0, 1.0);
                }
                var at = (y * size + x) * 4;
                pixels[at] = 255;
                pixels[at + 1] = 255;
                pixels[at + 2] = 255;
                pixels[at + 3] = (byte)Math.Round(alpha * 255.0);
            }
        }
        return Convert.ToBase64String(pixels);
    }

    private static void AddBuiltinSprite(BuiltinSprite sprite,
        List<(JsonObject Document, ContentCompileArtifact Entry)> artifacts, Dictionary<string, string> hashes)
    {
        if (hashes.ContainsKey(sprite.AssetId + ".mesh"))
        {
            return;
        }
        var definition = new JsonObject
        {
            ["assetId"] = sprite.AssetId,
            ["kind"] = "sprite",
            ["pixels"] = BuiltinSpritePixels,
            ["round"] = sprite.Round,
        };
        var sourceHash = CanonicalJson.Hash(CanonicalJson.Serialize(definition));
        JsonObject Provenance() => new()
        {
            ["author"] = "SagaEngine contributors",
            ["license"] = "MPL-2.0",
            ["origin"] = "SagaEngine built-in sprite",
        };
        AddArtifact(Artifact(sprite.AssetId + ".mesh", "renderer.mesh", sourceHash,
            SpriteQuadPayload(1, 1, 0.5, 0.5), Provenance(), ["renderer.solid"]), artifacts, hashes);
        AddArtifact(Artifact(sprite.AssetId + ".material", "renderer.material", sourceHash, new JsonObject
        {
            ["albedo"] = new JsonObject
            {
                ["height"] = BuiltinSpritePixels,
                ["rgba8"] = BuiltinSpritePixelsRgba8(sprite.Round),
                ["width"] = BuiltinSpritePixels,
            },
            ["baseColor"] = new JsonArray(1.0, 1.0, 1.0, 1.0),
            ["shader"] = "renderer.solid",
            ["surface"] = "sprite",
        }, Provenance(), ["renderer.solid"]), artifacts, hashes);
    }

    /// Adds the built-in sprite an artifact id names, such as
    /// saga.primitive.sprite-circle.material or a terrain tile's picture.
    private static void ResolveBuiltinSprite(string artifactId,
        List<(JsonObject Document, ContentCompileArtifact Entry)> artifacts, Dictionary<string, string> hashes)
    {
        var sprite = BuiltinSprites.FirstOrDefault(item =>
            artifactId == item.AssetId + ".mesh" || artifactId == item.AssetId + ".material");
        if (sprite is not null)
        {
            AddBuiltinSprite(sprite, artifacts, hashes);
        }
        else if (BuiltinTerrainOf(artifactId) is { } terrain)
        {
            AddBuiltinTerrain(terrain.Kind, terrain.Edges, terrain.Corners, artifacts, hashes);
        }
    }

    /// Saga's terrains for tilemaps: 47 pictures each, one for every way a
    /// tile's sides join more of it (1 up, 2 right, 4 down, 8 left) and its
    /// inside corners, where two joined sides meet around a missing diagonal
    /// (1 up-right, 2 right-down, 4 down-left, 8 left-up). They are named
    /// saga.primitive.terrain-<kind>-<edges>, with -<corners> when it has
    /// any. The editor's tiles for them are SagaTerrainTiles
    /// (Engine/Source/Editor/EditorAuthoring/.../Tilemap.h).
    private static readonly string[] BuiltinTerrains = ["grass", "ground", "water"];

    private const int BuiltinTerrainPixels = 32;

    /// The inside corners a tile with these joined sides can have: each lies
    /// between two of them.
    internal static int BuiltinTerrainCornersPossible(int edges) =>
        ((edges & 1) != 0 && (edges & 2) != 0 ? 1 : 0) | ((edges & 2) != 0 && (edges & 4) != 0 ? 2 : 0) |
        ((edges & 4) != 0 && (edges & 8) != 0 ? 4 : 0) | ((edges & 8) != 0 && (edges & 1) != 0 ? 8 : 0);

    private static (string Kind, int Edges, int Corners)? BuiltinTerrainOf(string artifactId)
    {
        const string prefix = BuiltinPrimitivePrefix + "terrain-";
        if (!artifactId.StartsWith(prefix, StringComparison.Ordinal)) return null;
        var name = artifactId.EndsWith(".mesh", StringComparison.Ordinal) ? artifactId[prefix.Length..^".mesh".Length]
            : artifactId.EndsWith(".material", StringComparison.Ordinal) ? artifactId[prefix.Length..^".material".Length]
            : null;
        var parts = name?.Split('-') ?? Array.Empty<string>();
        static int? Number(string digits) =>
            digits.Length is >= 1 and <= 2 && digits.All(char.IsAsciiDigit) && !(digits.Length == 2 && digits[0] == '0') &&
            int.Parse(digits, System.Globalization.CultureInfo.InvariantCulture) is var value and <= 15 ? value : null;
        if (parts.Length is not (2 or 3) || !BuiltinTerrains.Contains(parts[0]) || Number(parts[1]) is not { } edges)
            return null;
        var corners = 0;
        if (parts.Length == 3)
        {
            // Written only when there is one, and only where two joined sides meet.
            if (Number(parts[2]) is not { } cornerBits || cornerBits == 0 ||
                (cornerBits & ~BuiltinTerrainCornersPossible(edges)) != 0)
                return null;
            corners = cornerBits;
        }
        return (parts[0], edges, corners);
    }

    /// Pixel art for one terrain tile: its own ground in the middle, a rim,
    /// with rounded corners, on each side that doesn't join more of it, and
    /// a small rounded rim in each inside corner.
    private static string BuiltinTerrainPixelsRgba8(string kind, int edges, int corners)
    {
        const int size = BuiltinTerrainPixels;
        const int last = size - 1;
        bool Open(int side) => (edges & side) == 0;
        var pixels = new byte[size * size * 4];
        for (var y = 0; y < size; ++y)
        {
            for (var x = 0; x < size; ++x)
            {
                // How far the pixel is from the nearest side that is open;
                // the picture's top row is y 0.
                var rim = int.MaxValue;
                if (Open(1)) rim = Math.Min(rim, y);
                if (Open(2)) rim = Math.Min(rim, last - x);
                if (Open(4)) rim = Math.Min(rim, last - y);
                if (Open(8)) rim = Math.Min(rim, x);
                // An inside corner: the rim curves around the missing diagonal.
                var cap = Open(1) ? y : int.MaxValue;
                foreach (var (bit, cornerX, cornerY) in new[] { (1, last, 0), (2, last, last), (4, 0, last), (8, 0, 0) })
                {
                    if ((corners & bit) == 0) continue;
                    var dx = Math.Abs(x - cornerX);
                    var dy = Math.Abs(y - cornerY);
                    var away = (int)Math.Floor(Math.Sqrt(dx * dx + dy * dy));
                    rim = Math.Min(rim, away);
                    // Seen from the side, grass grows round a corner at the top too.
                    if (cornerY == 0) cap = Math.Min(cap, away);
                }
                // A corner where two open sides meet is rounded off.
                var visible = true;
                foreach (var (sideX, sideY, cornerX, cornerY) in new[] { (8, 1, 0, 0), (2, 1, last, 0), (2, 4, last, last), (8, 4, 0, last) })
                {
                    if (!Open(sideX) || !Open(sideY)) continue;
                    const double radius = 3.0;
                    var dx = Math.Abs(x - cornerX);
                    var dy = Math.Abs(y - cornerY);
                    if (dx < radius && dy < radius &&
                        Math.Sqrt((radius - dx - 0.5) * (radius - dx - 0.5) + (radius - dy - 0.5) * (radius - dy - 0.5)) > radius)
                        visible = false;
                }
                // The same speckles every build: a hash of the pixel's place.
                var hash = (uint)(x * 73856093) ^ (uint)(y * 19349663) ^ (uint)(kind.Length * 83492791);
                hash = (hash ^ (hash >> 13)) * 0x5bd1e995u;
                var speck = (int)((hash ^ (hash >> 15)) & 0xFF);
                var (r, g, b) = kind switch
                {
                    "grass" => rim switch
                    {
                        0 => (52, 108, 44),
                        1 => (70, 134, 56),
                        _ => speck < 36 ? (80, 152, 64) : speck > 232 ? (128, 198, 96) : (95, 174, 75),
                    },
                    // Earth with a grass cap where its top is open, for a level seen from the side.
                    "ground" => cap <= 4 ? (cap == 0 ? (132, 206, 98) : cap == 4 ? (58, 116, 48) : (95, 174, 75))
                        : rim == 0 ? (92, 60, 36)
                        : speck < 50 ? (118, 78, 48) : speck > 228 ? (164, 114, 74) : (140, 94, 59),
                    _ => rim switch
                    {
                        0 or 1 => (214, 236, 250),
                        2 => (150, 200, 240),
                        _ => (x + y / 4 * 5) % 11 == 0 && y % 4 == 1 ? (122, 182, 236) : (63, 134, 214),
                    },
                };
                var at = (y * size + x) * 4;
                pixels[at] = (byte)r;
                pixels[at + 1] = (byte)g;
                pixels[at + 2] = (byte)b;
                pixels[at + 3] = visible ? (byte)255 : (byte)0;
            }
        }
        return Convert.ToBase64String(pixels);
    }

    private static void AddBuiltinTerrain(string kind, int edges, int corners,
        List<(JsonObject Document, ContentCompileArtifact Entry)> artifacts, Dictionary<string, string> hashes)
    {
        var assetId = BuiltinPrimitivePrefix + "terrain-" + kind + "-" + edges.ToString(System.Globalization.CultureInfo.InvariantCulture) +
            (corners == 0 ? "" : "-" + corners.ToString(System.Globalization.CultureInfo.InvariantCulture));
        if (hashes.ContainsKey(assetId + ".mesh")) return;
        var definition = new JsonObject
        {
            ["assetId"] = assetId,
            ["edges"] = edges,
            ["kind"] = "terrain",
            ["pixels"] = BuiltinTerrainPixels,
            ["terrain"] = kind,
        };
        if (corners != 0) definition["corners"] = corners;
        var sourceHash = CanonicalJson.Hash(CanonicalJson.Serialize(definition));
        JsonObject Provenance() => new()
        {
            ["author"] = "SagaEngine contributors",
            ["license"] = "MPL-2.0",
            ["origin"] = "SagaEngine built-in terrain",
        };
        AddArtifact(Artifact(assetId + ".mesh", "renderer.mesh", sourceHash,
            SpriteQuadPayload(1, 1, 0.5, 0.5), Provenance(), ["renderer.solid"]), artifacts, hashes);
        AddArtifact(Artifact(assetId + ".material", "renderer.material", sourceHash, new JsonObject
        {
            ["albedo"] = new JsonObject
            {
                ["height"] = BuiltinTerrainPixels,
                ["rgba8"] = BuiltinTerrainPixelsRgba8(kind, edges, corners),
                ["width"] = BuiltinTerrainPixels,
            },
            ["baseColor"] = new JsonArray(1.0, 1.0, 1.0, 1.0),
            ["shader"] = "renderer.solid",
            ["surface"] = "sprite",
        }, Provenance(), ["renderer.solid"]), artifacts, hashes);
    }

    private static readonly string[] SpriteLayers = ["Background", "Middle", "Foreground"];

    /// A scene's Sprite: its picture's MeshRenderer, then the runtime Sprite
    /// that says how it is drawn. Null when it is invalid. A 3D scene may
    /// show sprites too, as flat pictures standing in it.
    private static (JsonObject Renderer, JsonObject Sprite)? CompileSprite(JsonElement component, string entityId,
        List<(JsonObject Document, ContentCompileArtifact Entry)> artifacts, Dictionary<string, string> hashes,
        List<SagaProjectKit.Core.ProjectDiagnostic> diagnostics)
    {
        RejectUnknown(component, entityId + "#Sprite",
            ["type", "spriteAssetId", "color", "flipX", "flipY", "layer", "order", "sortByY"], diagnostics);
        var assetId = String(component, "spriteAssetId", entityId, diagnostics);
        var color = NumberArray(component, "color", entityId, diagnostics);
        var layer = String(component, "layer", entityId, diagnostics);
        var layerIndex = Array.IndexOf(SpriteLayers, layer);
        var valid = assetId.Length != 0 && color.Count == 4 && color.All(channel => channel is >= 0 and <= 1) &&
            layerIndex >= 0 &&
            component.TryGetProperty("flipX", out var flipX) && flipX.ValueKind is JsonValueKind.True or JsonValueKind.False &&
            component.TryGetProperty("flipY", out var flipY) && flipY.ValueKind is JsonValueKind.True or JsonValueKind.False &&
            component.TryGetProperty("order", out var order) && order.ValueKind == JsonValueKind.Number &&
            order.TryGetInt32(out var orderValue) && orderValue is >= -1000000 and <= 1000000 &&
            (!component.TryGetProperty("sortByY", out var sortByY) || sortByY.ValueKind is JsonValueKind.True or JsonValueKind.False);
        if (!valid)
        {
            diagnostics.Add(Error("Scene.Component.SpriteInvalid", entityId,
                "Sprite requires spriteAssetId, color[4] from 0 to 1, flipX, flipY, a layer of Background, " +
                "Middle or Foreground, and a whole order; sortByY is true or false."));
            return null;
        }
        var meshId = assetId + ".mesh";
        var materialId = assetId + ".material";
        ResolveBuiltinPrimitive(meshId, artifacts, hashes);
        ResolveBuiltinPrimitive(materialId, artifacts, hashes);
        if (!hashes.TryGetValue(meshId, out var meshHash) || !hashes.TryGetValue(materialId, out var materialHash))
        {
            diagnostics.Add(Error("Scene.Asset.Unresolved", entityId,
                "Sprite references a picture that did not compile."));
            return null;
        }
        var material = artifacts.FirstOrDefault(item => item.Entry.ArtifactId == materialId).Document;
        var surface = material?["payload"]?["surface"] as JsonValue;
        if (material is not null && (surface is null || !surface.TryGetValue<string>(out var name) || name != "sprite"))
        {
            diagnostics.Add(Error("Scene.Component.SpriteAssetNotSprite", entityId,
                "A Sprite shows a picture imported as a sprite; this asset is a model."));
            return null;
        }
        var renderer = new JsonObject
        {
            ["materialAssetId"] = materialId,
            ["materialHash"] = materialHash,
            ["meshAssetId"] = meshId,
            ["meshHash"] = meshHash,
            ["type"] = "MeshRenderer",
        };
        var sprite = new JsonObject
        {
            ["color"] = new JsonArray(color.Select(item => JsonValue.Create(item)).ToArray()),
            ["flipX"] = component.GetProperty("flipX").GetBoolean(),
            ["flipY"] = component.GetProperty("flipY").GetBoolean(),
            ["layer"] = layerIndex,
            ["order"] = component.GetProperty("order").GetInt32(),
            ["type"] = "Sprite",
        };
        // Seen from above: the lower on the screen is drawn in front.
        if (component.TryGetProperty("sortByY", out var sorted) && sorted.GetBoolean()) sprite["sortByY"] = true;
        return (renderer, sprite);
    }

    /// A sprite's flipbook: named clips of pictures, each frame resolved as
    /// a MeshRenderer would be. Null when it is invalid.
    private static JsonObject? CompileSpriteAnimation(JsonElement component, string entityId,
        List<(JsonObject Document, ContentCompileArtifact Entry)> artifacts, Dictionary<string, string> hashes,
        List<SagaProjectKit.Core.ProjectDiagnostic> diagnostics)
    {
        RejectUnknown(component, entityId + "#SpriteAnimation",
            ["type", "clips", "playing", "followMotion", "faceMovement", "view"], diagnostics);
        var playing = String(component, "playing", entityId, diagnostics);
        var view = "Side";
        if (component.TryGetProperty("view", out var viewValue))
            view = viewValue.ValueKind == JsonValueKind.String ? viewValue.GetString() ?? "" : "";
        var valid = component.TryGetProperty("clips", out var clips) && clips.ValueKind == JsonValueKind.Array &&
            clips.GetArrayLength() is >= 1 and <= 64 &&
            component.TryGetProperty("followMotion", out var follow) && follow.ValueKind is JsonValueKind.True or JsonValueKind.False &&
            component.TryGetProperty("faceMovement", out var face) && face.ValueKind is JsonValueKind.True or JsonValueKind.False &&
            view is "Side" or "TopDown";
        var names = new HashSet<string>(StringComparer.Ordinal);
        var compiledClips = new JsonArray();
        if (valid)
        {
            foreach (var clip in component.GetProperty("clips").EnumerateArray())
            {
                RejectUnknown(clip, entityId + "#SpriteAnimation.clip", ["name", "frames", "framesPerSecond", "loop", "events"],
                    diagnostics);
                if (clip.ValueKind != JsonValueKind.Object ||
                    !clip.TryGetProperty("name", out var name) || name.ValueKind != JsonValueKind.String ||
                    string.IsNullOrWhiteSpace(name.GetString()) || !names.Add(name.GetString()!) ||
                    !clip.TryGetProperty("framesPerSecond", out var fps) || fps.ValueKind != JsonValueKind.Number ||
                    fps.GetDouble() is not (> 0 and <= 120) ||
                    !clip.TryGetProperty("loop", out var loop) || loop.ValueKind is not (JsonValueKind.True or JsonValueKind.False) ||
                    !clip.TryGetProperty("frames", out var frames) || frames.ValueKind != JsonValueKind.Array ||
                    frames.GetArrayLength() is < 1 or > 256)
                {
                    valid = false;
                    break;
                }
                var compiledFrames = new JsonArray();
                foreach (var frame in frames.EnumerateArray())
                {
                    if (frame.ValueKind != JsonValueKind.String || string.IsNullOrWhiteSpace(frame.GetString()))
                    {
                        valid = false;
                        break;
                    }
                    var meshId = frame.GetString() + ".mesh";
                    var materialId = frame.GetString() + ".material";
                    ResolveBuiltinPrimitive(meshId, artifacts, hashes);
                    ResolveBuiltinPrimitive(materialId, artifacts, hashes);
                    if (!hashes.TryGetValue(meshId, out var meshHash) || !hashes.TryGetValue(materialId, out var materialHash))
                    {
                        diagnostics.Add(Error("Scene.Asset.Unresolved", entityId,
                            $"SpriteAnimation clip '{name.GetString()}' shows a picture that did not compile: {frame.GetString()}."));
                        return null;
                    }
                    compiledFrames.Add(new JsonObject
                    {
                        ["materialAssetId"] = materialId,
                        ["materialHash"] = materialHash,
                        ["meshAssetId"] = meshId,
                        ["meshHash"] = meshHash,
                    });
                }
                if (!valid) break;
                var compiledClip = new JsonObject
                {
                    ["frames"] = compiledFrames,
                    ["framesPerSecond"] = fps.GetDouble(),
                    ["loop"] = loop.GetBoolean(),
                    ["name"] = name.GetString(),
                };
                // Named moments on frames, from 1, that scripts wait for.
                if (clip.TryGetProperty("events", out var events))
                {
                    var compiledEvents = new JsonArray();
                    valid = events.ValueKind == JsonValueKind.Array && events.GetArrayLength() <= 16;
                    foreach (var item in valid ? events.EnumerateArray().ToList() : new List<JsonElement>())
                    {
                        RejectUnknown(item, entityId + "#SpriteAnimation.clip.event", ["frame", "name"], diagnostics);
                        if (item.ValueKind != JsonValueKind.Object ||
                            !item.TryGetProperty("frame", out var at) || at.ValueKind != JsonValueKind.Number ||
                            !at.TryGetInt32(out var atFrame) ||
                            atFrame < 1 || atFrame > compiledFrames.Count ||
                            !item.TryGetProperty("name", out var eventName) || eventName.ValueKind != JsonValueKind.String ||
                            string.IsNullOrWhiteSpace(eventName.GetString()))
                        {
                            valid = false;
                            break;
                        }
                        compiledEvents.Add(new JsonObject { ["frame"] = atFrame, ["name"] = eventName.GetString() });
                    }
                    if (!valid) break;
                    compiledClip["events"] = compiledEvents;
                }
                compiledClips.Add(compiledClip);
            }
        }
        if (!valid || !names.Contains(playing))
        {
            diagnostics.Add(Error("Scene.Component.SpriteAnimationInvalid", entityId,
                "SpriteAnimation needs 1 to 64 clips, each with a name of its own, 1 to 256 pictures, " +
                "0 to 120 frames a second and loop, at most 16 events on their frames, and plays one of them; " +
                "followMotion and faceMovement are true or false, and view is Side or TopDown."));
            return null;
        }
        var compiled = new JsonObject
        {
            ["clips"] = compiledClips,
            ["faceMovement"] = component.GetProperty("faceMovement").GetBoolean(),
            ["followMotion"] = component.GetProperty("followMotion").GetBoolean(),
            ["playing"] = playing,
            ["type"] = "SpriteAnimation",
        };
        if (view == "TopDown") compiled["view"] = view;
        return compiled;
    }

    /// A 2D camera's following, easing, bounds and pixel-perfect view.
    /// True when it is valid.
    private static bool CheckCamera2D(JsonElement component, string entityId,
        List<SagaProjectKit.Core.ProjectDiagnostic> diagnostics)
    {
        RejectUnknown(component, entityId + "#Camera2D",
            ["type", "followEntityId", "smoothing", "offset", "deadZone", "pixelsPerUnit", "bounds"], diagnostics);
        static bool Pair(JsonElement value, string name, out double x, out double y)
        {
            x = y = 0;
            if (!value.TryGetProperty(name, out var array) || array.ValueKind != JsonValueKind.Array ||
                array.GetArrayLength() != 2 || array.EnumerateArray().Any(item => item.ValueKind != JsonValueKind.Number))
                return false;
            x = array[0].GetDouble();
            y = array[1].GetDouble();
            return double.IsFinite(x) && double.IsFinite(y);
        }
        var valid = component.TryGetProperty("followEntityId", out var follow) && follow.ValueKind == JsonValueKind.String &&
            component.TryGetProperty("smoothing", out var smoothing) && smoothing.ValueKind == JsonValueKind.Number &&
            smoothing.GetDouble() is >= 0 and <= 10 &&
            component.TryGetProperty("pixelsPerUnit", out var pixels) && pixels.ValueKind == JsonValueKind.Number &&
            pixels.GetDouble() is >= 0 and <= 10000 &&
            Pair(component, "offset", out _, out _) &&
            Pair(component, "deadZone", out var deadX, out var deadY) && deadX >= 0 && deadY >= 0;
        if (valid && component.TryGetProperty("bounds", out var bounds))
        {
            RejectUnknown(bounds, entityId + "#Camera2D.bounds", ["min", "max"], diagnostics);
            valid = bounds.ValueKind == JsonValueKind.Object &&
                Pair(bounds, "min", out var minX, out var minY) && Pair(bounds, "max", out var maxX, out var maxY) &&
                minX < maxX && minY < maxY;
        }
        if (!valid)
            diagnostics.Add(Error("Scene.Component.Camera2DInvalid", entityId,
                "Camera2D requires followEntityId, smoothing 0..10, offset[2], deadZone[2] >= 0, pixelsPerUnit >= 0 " +
                "and, when it has bounds, a min below its max."));
        return valid;
    }

    /// How much an object moves with the camera: 1 as the world, 0 with the view.
    private static bool CheckParallax(JsonElement component, string entityId,
        List<SagaProjectKit.Core.ProjectDiagnostic> diagnostics)
    {
        RejectUnknown(component, entityId + "#Parallax", ["type", "factor"], diagnostics);
        var factor = NumberArray(component, "factor", entityId, diagnostics);
        if (factor.Count == 2 && factor.All(value => value is >= 0 and <= 2)) return true;
        diagnostics.Add(Error("Scene.Component.ParallaxInvalid", entityId, "Parallax requires factor[2], each 0..2."));
        return false;
    }

    /// <summary>How the screen fades out of the scene and into the next.</summary>
    private static bool CheckSceneFade(JsonElement component, string entityId,
        List<SagaProjectKit.Core.ProjectDiagnostic> diagnostics)
    {
        RejectUnknown(component, entityId + "#SceneFade", ["type", "fadeOut", "fadeIn", "color"], diagnostics);
        static bool Seconds(JsonElement value, string name) =>
            value.TryGetProperty(name, out var seconds) && seconds.ValueKind == JsonValueKind.Number &&
            seconds.TryGetDouble(out var number) && number is >= 0 and <= 5;
        var color = component.TryGetProperty("color", out var colorValue) && colorValue.ValueKind == JsonValueKind.Array &&
            colorValue.GetArrayLength() == 3 && colorValue.EnumerateArray().All(item =>
                item.ValueKind == JsonValueKind.Number && item.TryGetDouble(out var channel) && channel is >= 0 and <= 1);
        if (Seconds(component, "fadeOut") && Seconds(component, "fadeIn") && color) return true;
        diagnostics.Add(Error("Scene.Component.SceneFadeInvalid", entityId,
            "SceneFade requires fadeOut and fadeIn from 0 to 5 seconds and color[3], each 0..1."));
        return false;
    }

    /// <summary>Which way and how hard things fall in a 2D scene; 0, 0 seen from above.</summary>
    private static bool CheckGravity2D(JsonElement component, string entityId,
        List<SagaProjectKit.Core.ProjectDiagnostic> diagnostics)
    {
        RejectUnknown(component, entityId + "#Gravity2D", ["type", "gravity"], diagnostics);
        if (component.TryGetProperty("gravity", out var gravity) && gravity.ValueKind == JsonValueKind.Array &&
            gravity.GetArrayLength() == 2 && gravity.EnumerateArray().All(item =>
                item.ValueKind == JsonValueKind.Number && item.TryGetDouble(out var value) &&
                double.IsFinite(value) && value is >= -1000 and <= 1000))
            return true;
        diagnostics.Add(Error("Scene.Component.Gravity2DInvalid", entityId,
            "Gravity2D requires gravity[2], across and up, each from -1000 to 1000."));
        return false;
    }

    private const int MaxJoints2DPerEntity = 8;

    /// <summary>
    /// A 2D joint from its object to another object, or to the world. The
    /// connected object's id (empty for the world) when it is valid, null
    /// when not.
    /// </summary>
    private static string? CheckJoint2D(JsonElement component, string entityId,
        List<SagaProjectKit.Core.ProjectDiagnostic> diagnostics)
    {
        RejectUnknown(component, entityId + "#Joint2D",
            ["type", "joint", "connectedEntityId", "anchor", "connectedAnchor", "axis", "collideConnected", "limit",
             "motor", "spring", "breakForce"], diagnostics);
        static bool Pair(JsonElement value, string name, out double first, out double second)
        {
            first = second = 0;
            if (!value.TryGetProperty(name, out var pair) || pair.ValueKind != JsonValueKind.Array ||
                pair.GetArrayLength() != 2 || pair.EnumerateArray().Any(item => item.ValueKind != JsonValueKind.Number))
                return false;
            first = pair[0].GetDouble();
            second = pair[1].GetDouble();
            return double.IsFinite(first) && double.IsFinite(second);
        }
        var joint = component.TryGetProperty("joint", out var jointValue) && jointValue.ValueKind == JsonValueKind.String
            ? jointValue.GetString()! : "";
        var connected = component.TryGetProperty("connectedEntityId", out var connectedValue) &&
            connectedValue.ValueKind == JsonValueKind.String ? connectedValue.GetString() : null;
        var distance = joint == "Distance";
        var sliding = joint is "Slider" or "Wheel";
        var valid = joint is "Hinge" or "Distance" or "Slider" or "Wheel" or "Weld" && connected is not null &&
            connected != entityId && Pair(component, "anchor", out var anchorX, out var anchorY) &&
            Math.Abs(anchorX) <= 10000 && Math.Abs(anchorY) <= 10000;
        if (valid && component.TryGetProperty("connectedAnchor", out _))
            valid = distance && Pair(component, "connectedAnchor", out var farX, out var farY) &&
                Math.Abs(farX) <= 10000 && Math.Abs(farY) <= 10000;
        if (valid && component.TryGetProperty("axis", out _))
            valid = sliding && Pair(component, "axis", out var axisX, out var axisY) &&
                Math.Abs(axisX) <= 10000 && Math.Abs(axisY) <= 10000 && Math.Sqrt(axisX * axisX + axisY * axisY) >= 1e-6;
        if (valid && component.TryGetProperty("collideConnected", out var collide))
            valid = collide.ValueKind is JsonValueKind.True or JsonValueKind.False;
        if (valid && component.TryGetProperty("limit", out _))
        {
            // A Hinge turns at most about 178 degrees each way.
            var most = joint == "Hinge" ? 3.1 : 10000;
            valid = joint != "Weld" && Pair(component, "limit", out var lower, out var upper) && lower <= upper &&
                lower >= -most && upper <= most && (!distance || lower >= 0);
        }
        if (valid && component.TryGetProperty("motor", out _))
            valid = joint != "Weld" && Pair(component, "motor", out var speed, out var force) &&
                Math.Abs(speed) <= 1000 && force is >= 0 and <= 1e7;
        if (valid && component.TryGetProperty("spring", out _))
            valid = Pair(component, "spring", out var hertz, out var damping) && hertz is >= 0 and <= 60 &&
                damping is >= 0 and <= 10;
        if (valid && component.TryGetProperty("breakForce", out var breakForce))
            valid = breakForce.ValueKind == JsonValueKind.Number && breakForce.TryGetDouble(out var newtons) &&
                newtons is >= 0 and <= 1e9;
        if (valid) return connected;
        diagnostics.Add(Error("Scene.Component.Joint2DInvalid", entityId,
            "Joint2D requires joint (Hinge, Distance, Slider, Wheel or Weld), connectedEntityId (another object, " +
            "or empty for the world) and anchor[2]; connectedAnchor is for Distance, axis for Slider and Wheel, and " +
            "limit, motor, spring and breakForce must be in range."));
        return null;
    }
}
