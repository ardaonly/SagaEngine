// SPDX-License-Identifier: MPL-2.0

using System.Buffers.Binary;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace SagaPackager;

/// Animated characters: the joint weights of a model's vertices, the joints and
/// animations its first surface carries, and the scene object that plays them.
internal static partial class ContentCompiler
{
    private const int MaxJoints = 128;
    private const int MaxCharacterClips = 256;
    private const int MaxCharacterKeys = 524288;
    private const long MaxClipMicros = 3_600_000_000;

    /// Passes the joints each vertex follows on with the mesh. False when they
    /// do not fit it; a model without them is a plain model.
    private static bool AddSkin(JsonElement geometry, JsonObject meshPayload)
    {
        var hasJoints = geometry.TryGetProperty("jointsU8", out _);
        if (hasJoints != geometry.TryGetProperty("weightsF32", out _)) return false;
        if (!hasJoints) return true;
        var vertices = Convert.FromBase64String(geometry.GetProperty("verticesF32").GetString()!).Length / ModelVertexBytes;
        var joints = ModelBuffer(geometry, "jointsU8", vertices * 4);
        var weights = PackedFloats(geometry, "weightsF32", vertices * 4);
        if (joints?.Length != vertices * 4 || weights?.Length != vertices * 4 || joints.Any(joint => joint >= MaxJoints))
            return false;
        for (var vertex = 0; vertex < weights.Length; vertex += 4)
        {
            var sum = 0f;
            for (var lane = 0; lane < 4; ++lane)
            {
                if (weights[vertex + lane] is not (>= 0 and <= 1)) return false;
                sum += weights[vertex + lane];
            }
            if (!(weights[vertex] > 0) || Math.Abs(sum - 1) > 0.01f) return false;
        }
        meshPayload["jointsU8"] = geometry.GetProperty("jointsU8").GetString();
        meshPayload["weightsF32"] = geometry.GetProperty("weightsF32").GetString();
        return true;
    }

    /// Little-endian floats in base64; null when they are missing, too many or not finite.
    private static float[]? PackedFloats(JsonElement source, string key, int maxCount)
    {
        var bytes = ModelBuffer(source, key, checked(maxCount * sizeof(float)));
        if (bytes is null || bytes.Length % sizeof(float) != 0) return null;
        var values = new float[bytes.Length / sizeof(float)];
        for (var index = 0; index < values.Length; ++index)
        {
            values[index] = BinaryPrimitives.ReadSingleLittleEndian(bytes.AsSpan(index * sizeof(float)));
            if (!float.IsFinite(values[index])) return null;
        }
        return values;
    }

    /// The joints and animations as the game reads them, or null when they are damaged.
    private static JsonObject? RigPayload(JsonElement rig)
    {
        if (!HasOnly(rig, "joints", "restF32", "inverseBindF32", "clips") ||
            !rig.TryGetProperty("joints", out var joints) || joints.ValueKind != JsonValueKind.Array ||
            joints.GetArrayLength() is < 1 or > MaxJoints ||
            !rig.TryGetProperty("clips", out var clips) || clips.ValueKind != JsonValueKind.Array ||
            clips.GetArrayLength() is < 1 or > MaxCharacterClips)
            return null;
        var count = joints.GetArrayLength();
        var index = 0;
        foreach (var joint in joints.EnumerateArray())
        {
            if (!HasOnly(joint, "name", "parent") || !HasText(joint, "name") ||
                !joint.TryGetProperty("parent", out var parent) || parent.ValueKind != JsonValueKind.Number ||
                !parent.TryGetInt32(out var above) || above < -1 || above >= index++)
                return null;
        }
        if (PackedFloats(rig, "restF32", count * 10)?.Length != count * 10 ||
            PackedFloats(rig, "inverseBindF32", count * 12)?.Length != count * 12)
            return null;
        var names = new HashSet<string>(StringComparer.Ordinal);
        var remaining = MaxCharacterKeys;
        foreach (var clip in clips.EnumerateArray())
        {
            if (!HasOnly(clip, "name", "loop", "durationMicros", "channels") || !HasText(clip, "name") ||
                clip.GetProperty("name").GetString()!.Length == 0 || !names.Add(clip.GetProperty("name").GetString()!) ||
                !clip.TryGetProperty("loop", out var loop) ||
                loop.ValueKind is not (JsonValueKind.True or JsonValueKind.False) ||
                !clip.TryGetProperty("durationMicros", out var duration) || duration.ValueKind != JsonValueKind.Number ||
                !duration.TryGetInt64(out var micros) || micros is < 0 or > MaxClipMicros ||
                !clip.TryGetProperty("channels", out var channels) || channels.ValueKind != JsonValueKind.Array ||
                channels.GetArrayLength() > MaxJoints * 3)
                return null;
            foreach (var channel in channels.EnumerateArray())
            {
                if (!HasOnly(channel, "joint", "target", "timesF32", "valuesF32") || !HasText(channel, "target") ||
                    !channel.TryGetProperty("joint", out var joint) || joint.ValueKind != JsonValueKind.Number ||
                    !joint.TryGetInt32(out var moved) || moved < 0 || moved >= count)
                    return null;
                var lanes = channel.GetProperty("target").GetString() switch
                {
                    "rotation" => 4,
                    "position" or "scale" => 3,
                    _ => 0,
                };
                if (lanes == 0 || PackedFloats(channel, "timesF32", remaining) is not { } times ||
                    PackedFloats(channel, "valuesF32", remaining * lanes)?.Length != times.Length * lanes)
                    return null;
                remaining -= times.Length;
                var previous = 0f;
                foreach (var time in times)
                {
                    if (time < previous || time > micros / 1e6 + 0.001) return null;
                    previous = time;
                }
            }
        }
        return JsonNode.Parse(rig.GetRawText())!.AsObject();
    }

    private static bool HasOnly(JsonElement value, params string[] keys) =>
        value.ValueKind == JsonValueKind.Object && value.EnumerateObject().All(item => keys.Contains(item.Name));

    private static bool HasText(JsonElement value, string key) =>
        value.TryGetProperty(key, out var text) && text.ValueKind == JsonValueKind.String;

    /// A character that plays its animations on the models under it. Null when it is invalid.
    private static JsonObject? CompileCharacterAnimation(JsonElement component, string entityId,
        List<(JsonObject Document, ContentCompileArtifact Entry)> artifacts, Dictionary<string, string> hashes,
        List<SagaProjectKit.Core.ProjectDiagnostic> diagnostics)
    {
        RejectUnknown(component, entityId + "#CharacterAnimation",
            ["type", "rigAssetId", "clips", "playing", "speed", "transition"], diagnostics);
        var rigId = String(component, "rigAssetId", entityId, diagnostics);
        var playing = String(component, "playing", entityId, diagnostics);
        var speed = Number(component, "speed", entityId, diagnostics);
        var transition = Number(component, "transition", entityId, diagnostics);
        var names = new HashSet<string>(StringComparer.Ordinal);
        var compiled = new JsonArray();
        var valid = speed is > 0 and <= 10 && transition is >= 0 and <= 5 &&
            component.TryGetProperty("clips", out var clips) && clips.ValueKind == JsonValueKind.Array &&
            clips.GetArrayLength() is >= 1 and <= MaxCharacterClips;
        if (valid)
        {
            foreach (var clip in component.GetProperty("clips").EnumerateArray())
            {
                valid = HasOnly(clip, "name", "loop") && HasText(clip, "name") &&
                    clip.GetProperty("name").GetString()!.Length != 0 && names.Add(clip.GetProperty("name").GetString()!) &&
                    clip.TryGetProperty("loop", out var loop) && loop.ValueKind is JsonValueKind.True or JsonValueKind.False;
                if (!valid) break;
                compiled.Add(new JsonObject
                {
                    ["loop"] = clip.GetProperty("loop").GetBoolean(),
                    ["name"] = clip.GetProperty("name").GetString(),
                });
            }
        }
        if (!valid || !names.Contains(playing))
        {
            diagnostics.Add(Error("Scene.Component.CharacterAnimationInvalid", entityId,
                "CharacterAnimation needs 1 to 256 clips with names of their own, plays one of them at a speed above 0 " +
                "and up to 10, and changes between them in 0 to 5 seconds."));
            return null;
        }
        var rig = artifacts.FirstOrDefault(item => item.Entry.ArtifactId == rigId).Document;
        if (rig is null || !hashes.TryGetValue(rigId, out var rigHash))
        {
            diagnostics.Add(Error("Scene.Asset.Unresolved", entityId,
                "CharacterAnimation references a character that did not compile."));
            return null;
        }
        var held = rig["payload"]!["clips"]!.AsArray().Select(clip => clip!["name"]!.GetValue<string>())
            .ToHashSet(StringComparer.Ordinal);
        if (names.FirstOrDefault(name => !held.Contains(name)) is { } missing)
        {
            diagnostics.Add(Error("Scene.Component.CharacterClipMissing", entityId,
                $"The character has no animation called '{missing}'."));
            return null;
        }
        return new JsonObject
        {
            ["clips"] = compiled,
            ["playing"] = playing,
            ["rigAssetId"] = rigId,
            ["rigHash"] = rigHash,
            ["speed"] = speed,
            ["transition"] = transition,
            ["type"] = "CharacterAnimation",
        };
    }
}
