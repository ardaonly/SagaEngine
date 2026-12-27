// SPDX-License-Identifier: MPL-2.0

using System.Buffers.Binary;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace SagaPackager;

internal static partial class ContentCompiler
{
    private const int ModelVertexBytes = 8 * sizeof(float);

    // A validated project model is already packed. Keep those bytes unchanged.
    private static JsonObject TrianglePayload(string vertices, string indices) => new()
    {
        ["primitive"] = "triangles",
        ["verticesF32"] = vertices,
        ["indicesU32"] = indices,
    };

    // Generated profiles, quad meshes and sprites use the same layout as imported models.
    private sealed class TriangleWriter(int vertexCount, int triangleCount)
    {
        private readonly byte[] vertices = new byte[checked(vertexCount * ModelVertexBytes)];
        private readonly byte[] indices = new byte[checked(triangleCount * 3 * sizeof(uint))];
        private int vertexOffset;
        private int indexOffset;

        private void Lane(double value)
        {
            BinaryPrimitives.WriteSingleLittleEndian(vertices.AsSpan(vertexOffset), (float)value);
            vertexOffset += sizeof(float);
        }

        public void Vertex(double x, double y, double z, double nx, double ny, double nz, double u, double v)
        {
            Lane(x); Lane(y); Lane(z);
            Lane(nx); Lane(ny); Lane(nz);
            Lane(u); Lane(v);
        }

        private void Index(int value)
        {
            if ((uint)value >= vertices.Length / ModelVertexBytes)
                throw new InvalidOperationException("Generated triangle refers to a missing vertex.");
            BinaryPrimitives.WriteUInt32LittleEndian(indices.AsSpan(indexOffset), (uint)value);
            indexOffset += sizeof(uint);
        }

        public void Triangle(int a, int b, int c)
        {
            Index(a); Index(b); Index(c);
        }

        public void Quad(int first)
        {
            Triangle(first, first + 1, first + 2);
            Triangle(first, first + 2, first + 3);
        }

        public JsonObject Finish()
        {
            if (vertexOffset != vertices.Length || indexOffset != indices.Length)
                throw new InvalidOperationException("Generated triangle buffers are incomplete.");
            return TrianglePayload(Convert.ToBase64String(vertices), Convert.ToBase64String(indices));
        }
    }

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
        var vertices = ModelBuffer(geometry, "verticesF32", 262144 * ModelVertexBytes);
        var indices = ModelBuffer(geometry, "indicesU32", 1572864 * sizeof(uint));
        if (vertices is null || vertices.Length % ModelVertexBytes != 0 ||
            indices is null || indices.Length % (3 * sizeof(uint)) != 0)
            return false;
        for (var p = 0; p < vertices.Length; p += sizeof(float))
        {
            if (!float.IsFinite(BinaryPrimitives.ReadSingleLittleEndian(vertices.AsSpan(p))))
                return false;
        }
        for (var p = 0; p < indices.Length; p += sizeof(uint))
        {
            if (BinaryPrimitives.ReadUInt32LittleEndian(indices.AsSpan(p)) >= vertices.Length / ModelVertexBytes)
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
