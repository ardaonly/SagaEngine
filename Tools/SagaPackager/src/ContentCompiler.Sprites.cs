// SPDX-License-Identifier: MPL-2.0

using System.Buffers.Binary;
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
        float[] vertices =
        [
            (float)left, (float)bottom, 0, 0, 0, 1, 0, 1,
            (float)right, (float)bottom, 0, 0, 0, 1, 1, 1,
            (float)right, (float)top, 0, 0, 0, 1, 1, 0,
            (float)left, (float)top, 0, 0, 0, 1, 0, 0,
        ];
        uint[] indices = [0, 1, 2, 0, 2, 3];
        var vertexBytes = new byte[vertices.Length * sizeof(float)];
        for (var i = 0; i < vertices.Length; ++i)
            BinaryPrimitives.WriteSingleLittleEndian(vertexBytes.AsSpan(i * sizeof(float)), vertices[i]);
        var indexBytes = new byte[indices.Length * sizeof(uint)];
        for (var i = 0; i < indices.Length; ++i)
            BinaryPrimitives.WriteUInt32LittleEndian(indexBytes.AsSpan(i * sizeof(uint)), indices[i]);
        return new JsonObject
        {
            ["primitive"] = "triangles",
            ["verticesF32"] = Convert.ToBase64String(vertexBytes),
            ["indicesU32"] = Convert.ToBase64String(indexBytes),
        };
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
    /// saga.primitive.sprite-circle.material.
    private static void ResolveBuiltinSprite(string artifactId,
        List<(JsonObject Document, ContentCompileArtifact Entry)> artifacts, Dictionary<string, string> hashes)
    {
        var sprite = BuiltinSprites.FirstOrDefault(item =>
            artifactId == item.AssetId + ".mesh" || artifactId == item.AssetId + ".material");
        if (sprite is not null)
        {
            AddBuiltinSprite(sprite, artifacts, hashes);
        }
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
            ["type", "spriteAssetId", "color", "flipX", "flipY", "layer", "order"], diagnostics);
        var assetId = String(component, "spriteAssetId", entityId, diagnostics);
        var color = NumberArray(component, "color", entityId, diagnostics);
        var layer = String(component, "layer", entityId, diagnostics);
        var layerIndex = Array.IndexOf(SpriteLayers, layer);
        var valid = assetId.Length != 0 && color.Count == 4 && color.All(channel => channel is >= 0 and <= 1) &&
            layerIndex >= 0 &&
            component.TryGetProperty("flipX", out var flipX) && flipX.ValueKind is JsonValueKind.True or JsonValueKind.False &&
            component.TryGetProperty("flipY", out var flipY) && flipY.ValueKind is JsonValueKind.True or JsonValueKind.False &&
            component.TryGetProperty("order", out var order) && order.ValueKind == JsonValueKind.Number &&
            order.TryGetInt32(out var orderValue) && orderValue is >= -1000000 and <= 1000000;
        if (!valid)
        {
            diagnostics.Add(Error("Scene.Component.SpriteInvalid", entityId,
                "Sprite requires spriteAssetId, color[4] from 0 to 1, flipX, flipY, a layer of Background, " +
                "Middle or Foreground, and a whole order."));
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
        return (renderer, sprite);
    }

    /// A sprite's flipbook: named clips of pictures, each frame resolved as
    /// a MeshRenderer would be. Null when it is invalid.
    private static JsonObject? CompileSpriteAnimation(JsonElement component, string entityId,
        List<(JsonObject Document, ContentCompileArtifact Entry)> artifacts, Dictionary<string, string> hashes,
        List<SagaProjectKit.Core.ProjectDiagnostic> diagnostics)
    {
        RejectUnknown(component, entityId + "#SpriteAnimation",
            ["type", "clips", "playing", "followMotion", "faceMovement"], diagnostics);
        var playing = String(component, "playing", entityId, diagnostics);
        var valid = component.TryGetProperty("clips", out var clips) && clips.ValueKind == JsonValueKind.Array &&
            clips.GetArrayLength() is >= 1 and <= 64 &&
            component.TryGetProperty("followMotion", out var follow) && follow.ValueKind is JsonValueKind.True or JsonValueKind.False &&
            component.TryGetProperty("faceMovement", out var face) && face.ValueKind is JsonValueKind.True or JsonValueKind.False;
        var names = new HashSet<string>(StringComparer.Ordinal);
        var compiledClips = new JsonArray();
        if (valid)
        {
            foreach (var clip in component.GetProperty("clips").EnumerateArray())
            {
                RejectUnknown(clip, entityId + "#SpriteAnimation.clip", ["name", "frames", "framesPerSecond", "loop"],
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
                compiledClips.Add(new JsonObject
                {
                    ["frames"] = compiledFrames,
                    ["framesPerSecond"] = fps.GetDouble(),
                    ["loop"] = loop.GetBoolean(),
                    ["name"] = name.GetString(),
                });
            }
        }
        if (!valid || !names.Contains(playing))
        {
            diagnostics.Add(Error("Scene.Component.SpriteAnimationInvalid", entityId,
                "SpriteAnimation needs 1 to 64 clips, each with a name of its own, 1 to 256 pictures, " +
                "0 to 120 frames a second and loop, and plays one of them; followMotion and faceMovement are true or false."));
            return null;
        }
        return new JsonObject
        {
            ["clips"] = compiledClips,
            ["faceMovement"] = component.GetProperty("faceMovement").GetBoolean(),
            ["followMotion"] = component.GetProperty("followMotion").GetBoolean(),
            ["playing"] = playing,
            ["type"] = "SpriteAnimation",
        };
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
}
