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
    private readonly record struct ProfileKnot(string Id, (double X, double Y) At,
        (double X, double Y)? Incoming, (double X, double Y)? Outgoing);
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
        RejectUnknown(profile, path + "#geometry.profile",
            ["layerId", "pivot", "closed", "points", "uvRect", "thickness", "bodyUv"], diagnostics);
        if (diagnostics.Count != before) return null;
        if (ProfileId(profile, "layerId") is null || !ProfileXY(profile, "pivot", out var px, out var py))
            return Fail("Invalid", "Supply a layer ID and a finite XY pivot within +/-16384 scene units.");
        double thickness = 0;
        if (profile.TryGetProperty("thickness", out var depth) && !ProfileThickness(depth, out thickness))
            return Fail("Thickness", "Use 0 for a flat drawing or 0.00001 to 16384 scene units for a solid.");

        // An atlas can reserve a swatch for the sides and back, separate from the artwork.
        (double U, double V)? bodyUv = null;
        if (profile.TryGetProperty("bodyUv", out _))
        {
            if (!ProfileXY(profile, "bodyUv", out var u, out var v) || u is < 0 or > 1 || v is < 0 or > 1)
                return Fail("Invalid", "Supply bodyUv as a texture sample [u, v] within [0, 1].");
            bodyUv = (u, v);
        }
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

        var knots = new List<ProfileKnot>(points.GetArrayLength());
        var ids = new HashSet<string>(StringComparer.Ordinal);
        foreach (var point in points.EnumerateArray())
        {
            if (point.ValueKind != JsonValueKind.Object || ProfileId(point, "id") is not string id ||
                !ids.Add(id) || !ProfileXY(point, "position", out var x, out var y))
                return Fail("Invalid", $"Point {knots.Count} needs a unique ID and an XY position within +/-16384.");
            RejectUnknown(point, $"{path}#geometry.profile.points[{knots.Count}]",
                ["id", "position", "inHandle", "outHandle"], diagnostics);
            if (diagnostics.Count != before) return null;
            (double X, double Y)? incoming = null, outgoing = null;
            if (point.TryGetProperty("inHandle", out _))
            {
                if (!ProfileXY(point, "inHandle", out var ix, out var iy))
                    return Fail("Invalid", $"Invalid incoming handle at {id}.");
                incoming = (ix, iy);
            }
            if (point.TryGetProperty("outHandle", out _))
            {
                if (!ProfileXY(point, "outHandle", out var ox, out var oy))
                    return Fail("Invalid", $"Invalid outgoing handle at {id}.");
                outgoing = (ox, oy);
            }
            knots.Add(new ProfileKnot(id, (x, y), incoming, outgoing));
        }
        if (!profile.TryGetProperty("closed", out var closed) || closed.ValueKind != JsonValueKind.True)
            return Fail("Open", $"Close the contour between {knots[^1].Id} and {knots[0].Id}.");

        // Same bounded sampling rule as the Canvas surface. Never discard authored
        // corners to make a curve fit. Straight profiles retain their exact vertices.
        int curved = 0;
        for (int i = 0; i < knots.Count; ++i)
            if (knots[i].Outgoing.HasValue || knots[(i + 1) % knots.Count].Incoming.HasValue) ++curved;
        int steps = 16;
        while (steps > 4 && knots.Count + (steps - 1) * curved > MaxProfilePoints) steps /= 2;
        if (knots.Count + (steps - 1) * curved > MaxProfilePoints)
            return Fail("PointCount", "Simplify the outline or straighten a curve to fit 256 vertices.");

        var vertices = new List<ProfilePoint>(knots.Count + (steps - 1) * curved);
        for (int i = 0; i < knots.Count; ++i)
        {
            var a = knots[i];
            var b = knots[(i + 1) % knots.Count];
            vertices.Add(new ProfilePoint(a.Id, (float)(a.At.X - px), (float)(a.At.Y - py)));
            if (!a.Outgoing.HasValue && !b.Incoming.HasValue) continue;
            var controlA = a.Outgoing ?? a.At;
            var controlB = b.Incoming ?? b.At;
            for (int j = 1; j < steps; ++j)
            {
                double t = (double)j / steps, u = 1 - t;
                double Evaluate(double p, double q, double r, double s) =>
                    (u * u * u * p + t * t * t * s) + (3 * u * t) * (u * q + t * r);
                double x = Evaluate(a.At.X, controlA.X, controlB.X, b.At.X);
                double y = Evaluate(a.At.Y, controlA.Y, controlB.Y, b.At.Y);
                vertices.Add(new ProfilePoint($"{a.Id}~{b.Id}#{j}", (float)(x - px), (float)(y - py)));
            }
        }
        // Check topology at the exact positions the GPU will receive.
        var positions = new Dictionary<(double, double), string>();
        foreach (var v in vertices)
            if (!positions.TryAdd((v.X, v.Y), v.Id))
                return Fail("DuplicatePoint", $"Points {positions[(v.X, v.Y)]} and {v.Id} coincide.");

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
            ProfileMesh(ordered, indices, uv, thickness, bodyUv);
    }

    private static string? ProfileId(JsonElement value, string key) =>
        value.TryGetProperty(key, out var item) && item.ValueKind == JsonValueKind.String &&
        item.GetString() is { Length: > 0 and <= 128 } id && !string.IsNullOrWhiteSpace(id) ? id : null;

    private static bool ProfileThickness(JsonElement value, out double thickness)
    {
        thickness = 0;
        if (value.ValueKind != JsonValueKind.Number || !value.TryGetDouble(out thickness)) return false;
        if (thickness != 0) return thickness is >= MinProfileEdge and <= 16384;
        // Only an explicit zero may remove the entire body, never numeric underflow.
        var token = value.GetRawText().AsSpan();
        int exponent = token.IndexOfAny('e', 'E');
        return !(exponent < 0 ? token : token[..exponent]).ContainsAnyInRange('1', '9');
    }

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
    private static List<int>? TriangulateProfile(ProfilePoint[] vertices)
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
        return triangles;
    }

    private static JsonObject ProfileMesh(ProfilePoint[] vertices, List<int> indices, UvRect uv,
        double thickness, (double U, double V)? bodyUv)
    {
        int n = vertices.Length;
        double left = vertices.Min(v => v.X), top = vertices.Max(v => v.Y);
        double width = vertices.Max(v => v.X) - left, height = top - vertices.Min(v => v.Y);
        // A solid has two caps and four private vertices per edge for hard normals.
        var data = new byte[(thickness > 0 ? 6 * n : n) * 8 * sizeof(float)];
        int offset = 0;
        void Write(double value)
        {
            BinaryPrimitives.WriteSingleLittleEndian(data.AsSpan(offset), (float)value);
            offset += sizeof(float);
        }
        (double U, double V) FaceUv(ProfilePoint v) =>
            (uv.Left + (v.X - left) / width * (uv.Right - uv.Left),
             uv.Top + (top - v.Y) / height * (uv.Bottom - uv.Top));
        void Vertex(ProfilePoint p, double z, double nx, double ny, double nz, (double U, double V) tex)
        {
            Write(p.X); Write(p.Y); Write(z);
            Write(nx); Write(ny); Write(nz);
            Write(tex.U); Write(tex.V);
        }
        foreach (var v in vertices)
            Vertex(v, 0, 0, 0, 1, FaceUv(v));

        if (thickness > 0)
        {
            // Front stays at z=0. Reuse its triangulation with reversed winding at the back.
            foreach (var v in vertices)
                Vertex(v, -thickness, 0, 0, -1, bodyUv ?? FaceUv(v));
            int frontCount = indices.Count;
            indices.EnsureCapacity(2 * frontCount + 6 * n);
            for (int i = 0; i < frontCount; i += 3)
                indices.AddRange([n + indices[i], n + indices[i + 2], n + indices[i + 1]]);

            // Unroll the wall once around the ordered contour, starting at the same
            // corner even if the author changed the start point or drawing direction.
            var lengths = new double[n];
            for (int i = 0; i < n; ++i)
            {
                var a = vertices[i];
                var b = vertices[(i + 1) % n];
                lengths[i] = double.Hypot(b.X - a.X, b.Y - a.Y);
            }
            double perimeter = lengths.Sum(), distance = 0, u = uv.Left;
            for (int i = 0; i < n; ++i)
            {
                var a = vertices[i];
                var b = vertices[(i + 1) % n];
                double nx = (b.Y - a.Y) / lengths[i], ny = (a.X - b.X) / lengths[i];
                distance += lengths[i];
                double nextU = uv.Left + distance / perimeter * (uv.Right - uv.Left);
                Vertex(a, 0, nx, ny, 0, bodyUv ?? (u, uv.Top));
                Vertex(a, -thickness, nx, ny, 0, bodyUv ?? (u, uv.Bottom));
                Vertex(b, -thickness, nx, ny, 0, bodyUv ?? (nextU, uv.Bottom));
                Vertex(b, 0, nx, ny, 0, bodyUv ?? (nextU, uv.Top));
                u = nextU;
                int k = 2 * n + 4 * i;
                indices.AddRange([k, k + 1, k + 2, k, k + 2, k + 3]);
            }
        }
        var elements = new byte[indices.Count * sizeof(uint)];
        for (int i = 0; i < indices.Count; ++i)
            BinaryPrimitives.WriteUInt32LittleEndian(elements.AsSpan(i * sizeof(uint)), (uint)indices[i]);
        return new JsonObject
        {
            ["primitive"] = "triangles",
            ["verticesF32"] = Convert.ToBase64String(data),
            ["indicesU32"] = Convert.ToBase64String(elements),
        };
    }
}
