// SPDX-License-Identifier: MPL-2.0

using System.Buffers.Binary;
using System.Text.Json;

namespace SagaPackager;

internal static partial class ContentCompiler
{
    // The project stores little-endian lanes, independent of native MeshVertex padding.
    // Bound allocation before decoding, and accept a single canonical base64 spelling.
    private static byte[]? ModelBuffer(JsonElement source, string key, int limit)
    {
        if (!source.TryGetProperty(key, out var value) || value.ValueKind != JsonValueKind.String)
            return null;
        var text = value.GetString()!;
        if (text.Length == 0 || text.Length > (limit + 2) / 3 * 4 || text.Length % 4 != 0)
            return null;
        try
        {
            var bytes = Convert.FromBase64String(text);
            return bytes.Length <= limit && Convert.ToBase64String(bytes) == text ? bytes : null;
        }
        catch (FormatException)
        {
            return null;
        }
    }

    private static bool ValidModelGeometry(JsonElement geometry)
    {
        const int stride = 8 * sizeof(float);
        var vertices = ModelBuffer(geometry, "verticesF32", 262144 * stride);
        var indices = ModelBuffer(geometry, "indicesU32", 1572864 * sizeof(uint));
        if (vertices is null || vertices.Length % stride != 0 ||
            indices is null || indices.Length % (3 * sizeof(uint)) != 0)
            return false;
        for (var p = 0; p < vertices.Length; p += sizeof(float))
        {
            if (!float.IsFinite(BinaryPrimitives.ReadSingleLittleEndian(vertices.AsSpan(p))))
                return false;
        }
        for (var p = 0; p < indices.Length; p += sizeof(uint))
        {
            if (BinaryPrimitives.ReadUInt32LittleEndian(indices.AsSpan(p)) >= vertices.Length / stride)
                return false;
        }
        return true;
    }

    private static bool ValidModelAlbedo(JsonElement image)
    {
        if (image.ValueKind != JsonValueKind.Object ||
            !image.TryGetProperty("width", out var w) || w.ValueKind != JsonValueKind.Number ||
            !w.TryGetInt32(out var width) || width is < 1 or > 2048 ||
            !image.TryGetProperty("height", out var h) || h.ValueKind != JsonValueKind.Number ||
            !h.TryGetInt32(out var height) || height is < 1 or > 2048)
            return false;
        var size = width * height * 4;
        return ModelBuffer(image, "rgba8", size)?.Length == size;
    }
}
