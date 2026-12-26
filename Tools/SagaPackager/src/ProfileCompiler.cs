// SPDX-License-Identifier: MPL-2.0

using System.Buffers.Binary;
using System.Text.Json;
using System.Text.Json.Nodes;
using SagaProjectKit.Core;

namespace SagaPackager;

internal static partial class ContentCompiler
{
    // A v2 static model owns one closed XY contour in scene units. Only the
    // resulting triangles travel to the renderer. IDs stay in the source.
    private const int MaxProfilePoints = 256;
    private const double MinProfileEdge = 0.00001;
    private readonly record struct ProfilePoint(string Id, double X, double Y);
    private readonly record struct UvRect(double Left, double Top, double Right, double Bottom);

    private static JsonObject? CompileProfile(JsonElement geometry, string path, List<ProjectDiagnostic> diagnostics)
    {
        JsonObject? Fail(string code, string message)
        {
            diagnostics.Add(Error("Asset.Source.Profile" + code, path + "#geometry.profile", message));
            return null;
        }

        var before = diagnostics.Count;
        RejectUnknown(geometry, path + "#geometry", ["profile"], diagnostics);
        if (!geometry.TryGetProperty("profile", out var profile) || profile.ValueKind != JsonValueKind.Object)
            return Fail("Invalid", "Expected a single editable profile.");
        RejectUnknown(profile, path + "#geometry.profile", ["layerId", "pivot", "closed", "points", "uvRect"], diagnostics);
        if (diagnostics.Count != before) return null;
        if (ProfileId(profile, "layerId") is null || !ProfileXY(profile, "pivot", out var px, out var py))
            return Fail("Invalid", "Supply a layer ID and a finite XY pivot within +/-16384 scene units.");
        // Use the whole image unless the front shares an atlas with other faces.
        var uv = new UvRect(0, 0, 1, 1);
        if (profile.TryGetProperty("uvRect", out var rect))
        {
            if (rect.ValueKind != JsonValueKind.Array || rect.GetArrayLength() != 4 ||
                rect.EnumerateArray().Any(v => v.ValueKind != JsonValueKind.Number ||
                    !v.TryGetDouble(out var t) || t is < 0 or > 1))
                return Fail("Invalid", "Supply uvRect as [left, top, right, bottom] within [0, 1].");
            uv = new UvRect(rect[0].GetDouble(), rect[1].GetDouble(), rect[2].GetDouble(), rect[3].GetDouble());
            if ((float)uv.Left >= (float)uv.Right || (float)uv.Top >= (float)uv.Bottom)
                return Fail("Invalid", "The UV rectangle needs positive width and height.");
        }
        if (!profile.TryGetProperty("points", out var points) || points.ValueKind != JsonValueKind.Array ||
            points.GetArrayLength() is < 3 or > MaxProfilePoints)
            return Fail("PointCount", $"A profile needs 3 to {MaxProfilePoints} points.");

        var vertices = new List<ProfilePoint>(points.GetArrayLength());
        var ids = new HashSet<string>(StringComparer.Ordinal);
        var positions = new Dictionary<(double, double), string>();
        foreach (var point in points.EnumerateArray())
        {
            if (point.ValueKind != JsonValueKind.Object || ProfileId(point, "id") is not string id ||
                !ids.Add(id) || !ProfileXY(point, "position", out var x, out var y))
                return Fail("Invalid", $"Point {vertices.Count} needs a unique ID and an XY position within +/-16384.");
            RejectUnknown(point, $"{path}#geometry.profile.points[{vertices.Count}]", ["id", "position"], diagnostics);
            if (diagnostics.Count != before) return null;

            // Check topology at the exact positions the GPU will receive.
            // Keep double precision for differences and cross products.
            var v = new ProfilePoint(id, (float)(x - px), (float)(y - py));
            if (!positions.TryAdd((v.X, v.Y), id))
                return Fail("DuplicatePoint", $"Points {positions[(v.X, v.Y)]} and {id} coincide.");
            vertices.Add(v);
        }
        if (!profile.TryGetProperty("closed", out var closed) || closed.ValueKind != JsonValueKind.True)
            return Fail("Open", $"Close the contour between {vertices[^1].Id} and {vertices[0].Id}.");

        int n = vertices.Count;
        for (int i = 0; i < n; ++i)
        {
            var a = vertices[i];
            var b = vertices[(i + 1) % n];
            var c = vertices[(i + 2) % n];
            double dx = b.X - a.X, dy = b.Y - a.Y;
            if (dx * dx + dy * dy < MinProfileEdge * MinProfileEdge)
                return Fail("ShortEdge", $"Edge {a.Id} to {b.Id} is shorter than 0.00001 scene units.");
            if (Turn(a, b, c) == 0 && dx * (c.X - b.X) + dy * (c.Y - b.Y) < 0)
                return Fail("Degenerate", $"Edges overlap at {b.Id}.");
            for (int j = i + 2; j < n; ++j)
            {
                if (i == 0 && j == n - 1) continue; // adjacent across the closing edge
                var start = vertices[j];
                var end = vertices[(j + 1) % n];
                if (Intersects(a, b, start, end))
                    return Fail("Intersection", $"Edges {a.Id} to {b.Id} and {start.Id} to {end.Id} cross or touch.");
            }
        }

        // Start at an extreme corner so reversed or cyclic input cooks the
        // same mesh. The turn there gives the winding of a simple contour.
        var first = vertices.MinBy(v => (v.X, v.Y));
        int startIndex = vertices.IndexOf(first);
        var ordered = vertices.Skip(startIndex).Concat(vertices.Take(startIndex)).ToArray();
        if (Turn(ordered[^1], first, ordered[1]) < 0)
            Array.Reverse(ordered, 1, n - 1);
        var indices = TriangulateProfile(ordered);
        return indices is null ? Fail("Degenerate", "Cannot form non-zero-area triangles.") :
            ProfileMesh(ordered, indices, uv);
    }

    private static string? ProfileId(JsonElement value, string key) =>
        value.TryGetProperty(key, out var item) && item.ValueKind == JsonValueKind.String &&
        item.GetString() is { Length: > 0 and <= 128 } id && !string.IsNullOrWhiteSpace(id) ? id : null;

    private static bool ProfileXY(JsonElement value, string key, out double x, out double y)
    {
        x = y = 0;
        return value.TryGetProperty(key, out var xy) && xy.ValueKind == JsonValueKind.Array &&
            xy.GetArrayLength() == 2 && xy[0].ValueKind == JsonValueKind.Number && xy[1].ValueKind == JsonValueKind.Number &&
            xy[0].TryGetDouble(out x) && xy[1].TryGetDouble(out y) && Math.Abs(x) <= 16384 && Math.Abs(y) <= 16384;
    }

    private static double Turn(ProfilePoint a, ProfilePoint b, ProfilePoint c) =>
        (b.X - a.X) * (c.Y - a.Y) - (b.Y - a.Y) * (c.X - a.X);

    private static bool Intersects(ProfilePoint a, ProfilePoint b, ProfilePoint c, ProfilePoint d) =>
        Math.Max(a.X, b.X) >= Math.Min(c.X, d.X) && Math.Max(c.X, d.X) >= Math.Min(a.X, b.X) &&
        Math.Max(a.Y, b.Y) >= Math.Min(c.Y, d.Y) && Math.Max(c.Y, d.Y) >= Math.Min(a.Y, b.Y) &&
        Turn(a, b, c) * Turn(a, b, d) <= 0 && Turn(c, d, a) * Turn(c, d, b) <= 0;

    // Clip only strictly convex ears. A point on the candidate diagonal
    // also blocks it: dropping a boundary vertex would leave a T-junction.
    private static int[]? TriangulateProfile(ProfilePoint[] vertices)
    {
        var remaining = Enumerable.Range(0, vertices.Length).ToList();
        var triangles = new List<int>((vertices.Length - 2) * 3);
        while (remaining.Count >= 3)
        {
            int count = remaining.Count;
            for (int i = 0; i < count; ++i)
            {
                int a = remaining[(i + count - 1) % count], b = remaining[i], c = remaining[(i + 1) % count];
                if (Turn(vertices[a], vertices[b], vertices[c]) <= 0) continue;
                if (remaining.Any(p => p != a && p != b && p != c &&
                    Turn(vertices[a], vertices[b], vertices[p]) >= 0 &&
                    Turn(vertices[b], vertices[c], vertices[p]) >= 0 &&
                    Turn(vertices[c], vertices[a], vertices[p]) >= 0)) continue;
                triangles.AddRange([a, b, c]);
                remaining.RemoveAt(i);
                break;
            }
            if (remaining.Count == count) return null;
        }
        return triangles.ToArray();
    }

    private static JsonObject ProfileMesh(ProfilePoint[] vertices, int[] indices, UvRect uv)
    {
        double left = vertices.Min(v => v.X), top = vertices.Max(v => v.Y);
        double width = vertices.Max(v => v.X) - left, height = top - vertices.Min(v => v.Y);
        var data = new byte[vertices.Length * 8 * sizeof(float)];
        int offset = 0;
        void Write(double value)
        {
            BinaryPrimitives.WriteSingleLittleEndian(data.AsSpan(offset), (float)value);
            offset += sizeof(float);
        }
        foreach (var v in vertices)
        {
            Write(v.X); Write(v.Y); Write(0);
            Write(0); Write(0); Write(1);
            Write(uv.Left + (v.X - left) / width * (uv.Right - uv.Left));
            Write(uv.Top + (top - v.Y) / height * (uv.Bottom - uv.Top));
        }
        var elements = new byte[indices.Length * sizeof(uint)];
        for (int i = 0; i < indices.Length; ++i)
            BinaryPrimitives.WriteUInt32LittleEndian(elements.AsSpan(i * sizeof(uint)), (uint)indices[i]);
        return new JsonObject
        {
            ["primitive"] = "triangles",
            ["verticesF32"] = Convert.ToBase64String(data),
            ["indicesU32"] = Convert.ToBase64String(elements),
        };
    }
}
