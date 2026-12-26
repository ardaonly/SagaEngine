// SPDX-License-Identifier: MPL-2.0
using System.Buffers.Binary;
using System.Numerics;
using System.Text.Json;
using System.Text.Json.Nodes;
using SagaProjectKit.Core;

namespace SagaPackager;

internal static partial class ContentCompiler
{
    // Faces share positions in the source. Split them at compile time for hard edges and per-face UVs.
    private static JsonObject? CompileQuadMesh(JsonElement geometry, string path, List<ProjectDiagnostic> diagnostics)
    {
        var location = path + "#geometry.quadMesh";
        JsonObject? Fail(string reason)
        {
            diagnostics.Add(Error("Asset.Source.QuadMeshInvalid", location, reason));
            return null;
        }

        var before = diagnostics.Count;
        RejectUnknown(geometry, path + "#geometry", ["quadMesh"], diagnostics);
        var mesh = geometry.GetProperty("quadMesh");
        if (mesh.ValueKind != JsonValueKind.Object) return Fail("Expected an editable solid.");
        RejectUnknown(mesh, location, ["vertices", "faces"], diagnostics);
        if (before != diagnostics.Count) return null;
        if (!mesh.TryGetProperty("vertices", out var positions) || positions.ValueKind != JsonValueKind.Array ||
            positions.GetArrayLength() is < 8 or > 514 ||
            !mesh.TryGetProperty("faces", out var faces) || faces.ValueKind != JsonValueKind.Array ||
            faces.GetArrayLength() is < 6 or > 512)
            return Fail("A solid needs 8 to 514 positions and 6 to 512 quad faces.");

        var points = new List<Vector3>();
        var unique = new HashSet<Vector3>();
        foreach (var v in positions.EnumerateArray())
        {
            if (v.ValueKind != JsonValueKind.Array || v.GetArrayLength() != 3 ||
                v.EnumerateArray().Any(c => c.ValueKind != JsonValueKind.Number ||
                    !c.TryGetSingle(out var x) || !float.IsFinite(x) || Math.Abs(x) > 16384))
                return Fail($"Position {points.Count} must have three finite coordinates within +/-16384.");
            var point = new Vector3(v[0].GetSingle(), v[1].GetSingle(), v[2].GetSingle());
            if (!unique.Add(point)) return Fail($"Position {points.Count} duplicates another position.");
            points.Add(point);
        }

        // One connected shell, with exactly one opposite directed edge for every edge.
        var edges = new Dictionary<(int, int), int>();
        var all = new List<int[]>();
        var data = new byte[faces.GetArrayLength() * 4 * 32];
        var indices = new byte[faces.GetArrayLength() * 6 * 4];
        int offset = 0, indexOffset = 0;
        void Write(float value)
        {
            BinaryPrimitives.WriteSingleLittleEndian(data.AsSpan(offset), value);
            offset += sizeof(float);
        }

        double volume6 = 0;
        foreach (var face in faces.EnumerateArray())
        {
            int number = all.Count;
            if (face.ValueKind != JsonValueKind.Array || face.GetArrayLength() != 4 ||
                face.EnumerateArray().Any(i => i.ValueKind != JsonValueKind.Number ||
                    !i.TryGetInt32(out var index) || index < 0 || index >= points.Count))
                return Fail($"Face {number} needs four position indices.");
            var ids = face.EnumerateArray().Select(i => i.GetInt32()).ToArray();
            if (ids.Distinct().Count() != 4) return Fail($"Face {number} repeats a corner.");
            var p = ids.Select(i => points[i]).ToArray();
            var normal = Vector3.Cross(p[1] - p[0], p[2] - p[0]);
            if (normal.LengthSquared() < 1e-14f) return Fail($"Face {number} is too small.");
            normal = Vector3.Normalize(normal);
            for (int i = 0; i < 4; i++)
            {
                int next = (i + 1) % 4;
                var turn = Vector3.Cross(p[next] - p[i], p[(i + 2) % 4] - p[next]);
                if (turn.LengthSquared() < 1e-14f || Vector3.Dot(Vector3.Normalize(turn), normal) < 0.9999f)
                    return Fail($"Face {number} must be a flat, convex quad.");
                if (!edges.TryAdd((ids[i], ids[next]), number))
                    return Fail($"Face {number} repeats an oriented edge.");
                Write(p[i].X); Write(p[i].Y); Write(p[i].Z);
                Write(normal.X); Write(normal.Y); Write(normal.Z);
                Write(i is 1 or 2 ? 1 : 0); Write(i < 2 ? 1 : 0);
            }
            foreach (int k in new[] { 0, 1, 2, 0, 2, 3 })
            {
                BinaryPrimitives.WriteInt32LittleEndian(indices.AsSpan(indexOffset), number * 4 + k);
                indexOffset += sizeof(int);
            }
            volume6 += Vector3.Dot(p[0] - points[0],
                Vector3.Cross(p[1] - p[0], p[2] - p[0]) + Vector3.Cross(p[2] - p[0], p[3] - p[0]));
            all.Add(ids);
        }

        if (edges.Keys.Any(e => !edges.ContainsKey((e.Item2, e.Item1))) ||
            edges.Keys.Select(e => e.Item1).Distinct().Count() != points.Count || points.Count != all.Count + 2)
            return Fail("Expected a closed shell without holes or unused positions.");
        var seen = new HashSet<int>();
        var pending = new Stack<int>();
        pending.Push(0);
        while (pending.TryPop(out int index))
        {
            if (!seen.Add(index)) continue;
            var f = all[index];
            for (int i = 0; i < 4; ++i) pending.Push(edges[(f[(i + 1) % 4], f[i])]);
        }
        if (seen.Count != all.Count || volume6 <= 0)
            return Fail("Expected one connected solid with outward-facing sides.");
        return new JsonObject
        {
            ["primitive"] = "triangles",
            ["verticesF32"] = Convert.ToBase64String(data),
            ["indicesU32"] = Convert.ToBase64String(indices)
        };
    }
}
