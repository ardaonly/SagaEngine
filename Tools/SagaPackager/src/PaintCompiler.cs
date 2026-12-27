// SPDX-License-Identifier: MPL-2.0
using System.Text.Json;
using System.Text.Json.Nodes;
using SagaProjectKit.Core;

namespace SagaPackager;

internal static partial class ContentCompiler
{
    // The file stores ordered, editable marks in 480 x 360 paper coordinates.
    // Only the game artifact carries pixels. Keep the pivot at the paper center
    // so changing one stroke never moves a placed sprite.
    private sealed record PaintMark(string Type, uint Ink, int Size, (int X, int Y)[] Points);

    private static JsonObject? CompilePaint(JsonElement geometry, string path, List<ProjectDiagnostic> diagnostics)
    {
        JsonObject? Invalid()
        {
            diagnostics.Add(Error("Asset.Source.PaintInvalid", path + "#geometry.paint",
                "Expected 1-512 paint marks, at most 16384 points on the 480 x 360 canvas and sizes from 1 to 64."));
            return null;
        }
        static bool Int(JsonElement v, int max, out int n)
        {
            n = -1;
            return v.ValueKind == JsonValueKind.Number && v.TryGetInt32(out n) && n >= 0 && n <= max;
        }

        var paint = geometry.GetProperty("paint");
        if (geometry.EnumerateObject().Count() != 1 || paint.ValueKind != JsonValueKind.Object ||
            paint.EnumerateObject().Count() != 1 || !paint.TryGetProperty("shapes", out var shapes) ||
            shapes.ValueKind != JsonValueKind.Array || shapes.GetArrayLength() is < 1 or > 512) return Invalid();
        var marks = new List<PaintMark>();
        var left = 16384;
        foreach (var item in shapes.EnumerateArray())
        {
            if (item.ValueKind != JsonValueKind.Object || item.EnumerateObject().Count() != 4 ||
                !item.TryGetProperty("type", out var kind) || kind.ValueKind != JsonValueKind.String ||
                !item.TryGetProperty("color", out var color) || !Int(color, 0xffffff, out var rgb) ||
                !item.TryGetProperty("size", out var size) || !Int(size, 64, out var diameter) || diameter == 0 ||
                !item.TryGetProperty("points", out var pts) || pts.ValueKind != JsonValueKind.Array ||
                pts.GetArrayLength() == 0 || (left -= pts.GetArrayLength()) < 0) return Invalid();
            var type = kind.GetString();
            if (type is not ("brush" or "erase" or "line" or "oval" or "rect") ||
                (type is not ("brush" or "erase") && pts.GetArrayLength() != 2)) return Invalid();
            var points = new (int X, int Y)[pts.GetArrayLength()];
            int i = 0;
            foreach (var point in pts.EnumerateArray())
            {
                if (point.ValueKind != JsonValueKind.Array || point.GetArrayLength() != 2 ||
                    !Int(point[0], 480, out var x) || !Int(point[1], 360, out var y)) return Invalid();
                points[i++] = (x * 4, y * 4);
            }
            if (type is "oval" or "rect" &&
                (points[0].X == points[1].X || points[0].Y == points[1].Y)) return Invalid();
            marks.Add(new(type, type == "erase" ? 0u : 0xff000000u | (uint)rgb, diameter * 4, points));
        }
        return new PaintRaster().Draw(marks);
    }

    // Four coverage samples per output pixel. Spans clip before writing, including
    // a brush whose center is exactly on the edge. Erasing clears earlier samples.
    private sealed class PaintRaster
    {
        private const int Width = 960, Height = 720, Stride = Width * 2;
        private readonly uint[] samples = new uint[Stride * Height * 2];
        private uint ink;

        private void Span(int y, double left, double right)
        {
            int a = Math.Max(0, (int)Math.Ceiling(left - 0.5));
            int b = Math.Min(Stride, (int)Math.Ceiling(right - 0.5));
            if (b > a) samples.AsSpan(y * Stride + a, b - a).Fill(ink);
        }

        private void Oval(int x, int y, int rx, int ry)
        {
            for (int row = Math.Max(0, y - ry); row < Math.Min(Height * 2, y + ry); ++row)
            {
                double t = (row + 0.5 - y) / ry;
                double half = rx * Math.Sqrt(1 - t * t);
                Span(row, x - half, x + half);
            }
        }

        // Draw the segment between round caps by intersecting the infinite
        // strip with the two perpendicular planes through its endpoints.
        private void Segment((int X, int Y) a, (int X, int Y) b, int r)
        {
            if (a == b) return;
            double dx = b.X - a.X, dy = b.Y - a.Y;
            double half = dy == 0 ? 0 : r * Math.Sqrt(dx * dx + dy * dy) / Math.Abs(dy);
            for (int y = Math.Max(0, Math.Min(a.Y, b.Y) - r); y < Math.Min(Height * 2, Math.Max(a.Y, b.Y) + r); ++y)
            {
                double v = y + 0.5;
                if (dy == 0) Span(y, Math.Min(a.X, b.X), Math.Max(a.X, b.X));
                else if (dx == 0)
                {
                    if (v > Math.Min(a.Y, b.Y) && v < Math.Max(a.Y, b.Y)) Span(y, a.X - r, a.X + r);
                }
                else
                {
                    double x = a.X + (v - a.Y) * dx / dy;
                    double first = a.X - (v - a.Y) * dy / dx, last = b.X - (v - b.Y) * dy / dx;
                    Span(y, Math.Max(x - half, Math.Min(first, last)), Math.Min(x + half, Math.Max(first, last)));
                }
            }
        }

        public JsonObject Draw(List<PaintMark> marks)
        {
            foreach (var mark in marks)
            {
                ink = mark.Ink;
                var p = mark.Points;
                var (x, y) = p[0];
                var (u, v) = p[^1];
                if (mark.Type == "oval")
                    Oval((x + u) / 2, (y + v) / 2, Math.Abs(x - u) / 2, Math.Abs(y - v) / 2);
                else if (mark.Type == "rect")
                {
                    for (int row = Math.Min(y, v); row < Math.Max(y, v); ++row)
                        Span(row, Math.Min(x, u), Math.Max(x, u));
                }
                else
                {
                    int r = mark.Size / 2;
                    for (int i = 0; i < p.Length; i++)
                    {
                        Oval(p[i].X, p[i].Y, r, r);
                        if (i > 0) Segment(p[i - 1], p[i], r);
                    }
                }
            }
            var rgba = new byte[Width * Height * 4];
            for (int y = 0, dest = 0; y < Height; ++y)
            for (int x = 0; x < Width; ++x)
            {
                int index = 2 * (y * Stride + x);
                uint a = samples[index], b = samples[index + 1], c = samples[index + Stride], d = samples[index + Stride + 1];
                int n = (int)((a >> 24) + (b >> 24) + (c >> 24) + (d >> 24)) / 255;
                // Straight RGBA. Average only covered samples to avoid black fringes.
                for (int shift = 16; shift >= 0; shift -= 8)
                {
                    uint sum = ((a >> shift) & 255) + ((b >> shift) & 255) + ((c >> shift) & 255) + ((d >> shift) & 255);
                    rgba[dest++] = n == 0 ? (byte)0 : (byte)((sum + n / 2) / n);
                }
                rgba[dest++] = (byte)((n * 255 + 2) / 4);
            }
            return new JsonObject { ["width"] = Width, ["height"] = Height, ["rgba8"] = Convert.ToBase64String(rgba) };
        }
    }
}
