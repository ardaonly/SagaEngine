// SPDX-License-Identifier: MPL-2.0

using System.Text.Json;
using System.Text.Json.Nodes;

namespace SagaPackager;

/// A Tilemap component holds a grid of tiles on its object's X/Y plane, the
/// plane a 2D scene is drawn on. The runtime has no tilemap of its own: the
/// compiled scene holds one object under the tilemap's object for each cell,
/// with the cell's place and its tile's mesh. A tile whose material is a
/// sprite's picture is drawn as a sprite, in the tilemap's layer. Solid cells
/// do not each get a collider: touching cells of the same kind are merged
/// into as few boxes as the grid allows, so a body slides along a floor or a
/// wall without catching on the seams between cells, and a one-way tile's
/// boxes hold from above only. The editor's rules for the component are the
/// same (Engine/Source/Editor/EditorAuthoring/Public/SagaEditor/SceneEditing/Tilemap.h).
internal static partial class ContentCompiler
{
    private const int TilemapCellLimit = 100000;

    private sealed record TilemapTile(string Name, string MeshId, string MaterialId, bool Solid, bool OneWay);

    private static readonly string[] TilemapLayers = ["Background", "Middle", "Foreground"];

    /// Checks a Tilemap component and returns the objects its cells become,
    /// or none when it breaks the rules.
    private static List<JsonObject> CompileTilemap(JsonElement component, string entityId, bool twoDimensional,
        List<(JsonObject Document, ContentCompileArtifact Entry)> artifacts, Dictionary<string, string> assetHashes,
        List<SagaProjectKit.Core.ProjectDiagnostic> diagnostics)
    {
        var subject = entityId + "#Tilemap";
        var errors = diagnostics.Count;
        RejectUnknown(component, subject, ["type", "cellSize", "tiles", "cells", "layer", "order"], diagnostics);
        // The draw order of tiles drawn as sprites: behind the sprites by default.
        var layerIndex = 0;
        if (component.TryGetProperty("layer", out var layerValue))
        {
            layerIndex = layerValue.ValueKind == JsonValueKind.String
                ? Array.IndexOf(TilemapLayers, layerValue.GetString()) : -1;
            if (layerIndex < 0)
                diagnostics.Add(Error("Scene.Component.TilemapInvalid", subject,
                    "A tilemap's layer is Background, Middle or Foreground."));
        }
        var order = 0;
        if (component.TryGetProperty("order", out var orderValue) &&
            (orderValue.ValueKind != JsonValueKind.Number || !orderValue.TryGetInt32(out order) ||
             order is < -1000000 or > 1000000))
            diagnostics.Add(Error("Scene.Component.TilemapInvalid", subject, "A tilemap's order is a whole number."));
        var cellSize = Number(component, "cellSize", entityId, diagnostics);
        if (!(cellSize > 0))
            diagnostics.Add(Error("Scene.Component.TilemapInvalid", subject, "Tilemap requires cellSize > 0."));
        var tiles = new Dictionary<string, TilemapTile>(StringComparer.Ordinal);
        if (!component.TryGetProperty("tiles", out var tileArray) || tileArray.ValueKind != JsonValueKind.Array)
            diagnostics.Add(Error("Scene.Component.TilemapInvalid", subject, "Tilemap requires a tiles array."));
        else
            foreach (var tile in tileArray.EnumerateArray())
            {
                RejectUnknown(tile, subject + "#tile",
                    ["tileId", "name", "meshAssetId", "materialAssetId", "solid", "oneWay", "terrain", "edges", "corners"],
                    diagnostics);
                // A terrain only guides the editor's painting: which tile a cell holds is already chosen.
                var hasTerrain = tile.TryGetProperty("terrain", out var terrainValue);
                if (hasTerrain && (terrainValue.ValueKind != JsonValueKind.String || string.IsNullOrEmpty(terrainValue.GetString())))
                    diagnostics.Add(Error("Scene.Component.TilemapInvalid", subject, "A tile's terrain is a name."));
                if (tile.TryGetProperty("edges", out var edgesValue) &&
                    (!hasTerrain || edgesValue.ValueKind != JsonValueKind.Number || !edgesValue.TryGetInt32(out var edges) ||
                     edges is < 0 or > 15))
                    diagnostics.Add(Error("Scene.Component.TilemapInvalid", subject,
                        "A terrain tile's edges are a whole number from 0 to 15."));
                if (tile.TryGetProperty("corners", out var cornersValue) &&
                    (!hasTerrain || cornersValue.ValueKind != JsonValueKind.Number || !cornersValue.TryGetInt32(out var corners) ||
                     corners < 0 || (corners & ~BuiltinTerrainCornersPossible(
                         tile.TryGetProperty("edges", out var sides) && sides.ValueKind == JsonValueKind.Number &&
                         sides.TryGetInt32(out var sideBits) ? sideBits : 0)) != 0))
                    diagnostics.Add(Error("Scene.Component.TilemapInvalid", subject,
                        "A terrain tile's inside corners lie between two of its joined sides."));
                var tileId = String(tile, "tileId", subject, diagnostics);
                var name = String(tile, "name", subject, diagnostics);
                var meshId = String(tile, "meshAssetId", subject, diagnostics);
                var materialId = String(tile, "materialAssetId", subject, diagnostics);
                if (!tile.TryGetProperty("solid", out var solid) || solid.ValueKind is not (JsonValueKind.True or JsonValueKind.False))
                {
                    diagnostics.Add(Error("Scene.Component.TilemapInvalid", subject, "Each tile requires solid true or false."));
                    continue;
                }
                var oneWay = false;
                if (tile.TryGetProperty("oneWay", out var oneWayValue))
                {
                    if (oneWayValue.ValueKind is not (JsonValueKind.True or JsonValueKind.False))
                        diagnostics.Add(Error("Scene.Component.TilemapInvalid", subject, "A tile's oneWay is true or false."));
                    else oneWay = oneWayValue.GetBoolean();
                    if (oneWay && (!solid.GetBoolean() || !twoDimensional))
                        diagnostics.Add(Error("Scene.Component.TilemapInvalid", subject,
                            $"Tile '{tileId}' is one-way: only a solid tile in a 2D scene can be."));
                }
                if (tileId.Length == 0) continue;
                if (!tiles.TryAdd(tileId, new TilemapTile(name, meshId, materialId, solid.GetBoolean(), oneWay)))
                    diagnostics.Add(Error("Scene.Component.TilemapInvalid", subject, $"Tile id '{tileId}' is used twice."));
                ResolveBuiltinPrimitive(meshId, artifacts, assetHashes);
                ResolveBuiltinPrimitive(materialId, artifacts, assetHashes);
                if (meshId.Length > 0 && materialId.Length > 0 &&
                    (!assetHashes.ContainsKey(meshId) || !assetHashes.ContainsKey(materialId)))
                    diagnostics.Add(Error("Scene.Asset.Unresolved", subject,
                        $"Tile '{tileId}' references an asset that did not compile."));
            }
        var cells = new List<(int X, int Y, string TileId)>();
        var places = new HashSet<(int, int)>();
        if (!component.TryGetProperty("cells", out var cellArray) || cellArray.ValueKind != JsonValueKind.Array)
            diagnostics.Add(Error("Scene.Component.TilemapInvalid", subject, "Tilemap requires a cells array."));
        else
            foreach (var cell in cellArray.EnumerateArray())
            {
                RejectUnknown(cell, subject + "#cell", ["x", "y", "tileId"], diagnostics);
                var x = Number(cell, "x", subject, diagnostics);
                var y = Number(cell, "y", subject, diagnostics);
                var tileId = String(cell, "tileId", subject, diagnostics);
                if (System.Math.Floor(x) != x || System.Math.Floor(y) != y ||
                    System.Math.Abs(x) > TilemapCellLimit || System.Math.Abs(y) > TilemapCellLimit)
                {
                    diagnostics.Add(Error("Scene.Component.TilemapInvalid", subject,
                        $"Cell x and y must be whole numbers from -{TilemapCellLimit} to {TilemapCellLimit}."));
                    continue;
                }
                if (!tiles.ContainsKey(tileId))
                    diagnostics.Add(Error("Scene.Component.TilemapInvalid", subject, $"Cell holds unknown tile '{tileId}'."));
                else if (!places.Add(((int)x, (int)y)))
                    diagnostics.Add(Error("Scene.Component.TilemapInvalid", subject, $"Two cells are at {x},{y}."));
                else cells.Add(((int)x, (int)y, tileId));
            }
        var generated = new List<JsonObject>();
        if (diagnostics.Count > errors) return generated;
        JsonArray Numbers(params double[] values) => new(values.Select(item => (JsonNode)JsonValue.Create(item)!).ToArray());
        bool IsSprite(string materialId) =>
            artifacts.FirstOrDefault(item => item.Entry.ArtifactId == materialId).Document?["payload"]?["surface"]
                is JsonValue surface && surface.TryGetValue<string>(out var surfaceName) && surfaceName == "sprite";
        foreach (var (x, y, tileId) in cells.OrderBy(item => item.Y).ThenBy(item => item.X))
        {
            var tile = tiles[tileId];
            var components = new List<JsonObject>
            {
                new()
                {
                    ["materialAssetId"] = tile.MaterialId,
                    ["materialHash"] = assetHashes[tile.MaterialId],
                    ["meshAssetId"] = tile.MeshId,
                    ["meshHash"] = assetHashes[tile.MeshId],
                    ["type"] = "MeshRenderer",
                },
                new()
                {
                    ["position"] = Numbers(x * cellSize, y * cellSize, 0),
                    ["rotation"] = Numbers(0, 0, 0, 1),
                    ["scale"] = Numbers(cellSize, cellSize, cellSize),
                    ["type"] = "Transform",
                },
            };
            if (IsSprite(tile.MaterialId))
                components.Add(new JsonObject
                {
                    ["color"] = Numbers(1, 1, 1, 1),
                    ["flipX"] = false,
                    ["flipY"] = false,
                    ["layer"] = layerIndex,
                    ["order"] = order,
                    ["type"] = "Sprite",
                });
            generated.Add(new JsonObject
            {
                ["components"] = new JsonArray(components.OrderBy(item => item["type"]!.GetValue<string>(), StringComparer.Ordinal)
                    .Select(item => (JsonNode)item).ToArray()),
                ["entityId"] = $"{entityId}/tile/{x},{y}",
                ["name"] = $"{tile.Name} {x},{y}",
                ["parentEntityId"] = entityId,
            });
        }
        generated.AddRange(MergedTileColliders(cells, tiles, entityId, cellSize));
        return generated;
    }

    /// The solid cells as boxes: each row's runs of touching cells of one
    /// kind, then runs of the same width stacked on each other, as one box.
    /// One-way tiles only join across, so each one-way box keeps a top a body
    /// can land on.
    private static List<JsonObject> MergedTileColliders(List<(int X, int Y, string TileId)> cells,
        Dictionary<string, TilemapTile> tiles, string entityId, double cellSize)
    {
        JsonArray Numbers(params double[] values) => new(values.Select(item => (JsonNode)JsonValue.Create(item)!).ToArray());
        var kindAt = new Dictionary<(int X, int Y), bool>();
        foreach (var (x, y, tileId) in cells)
            if (tiles[tileId].Solid) kindAt[(x, y)] = tiles[tileId].OneWay;
        // Runs along each row, bottom to top.
        var runs = new List<(int X, int Y, int Width, bool OneWay)>();
        foreach (var row in kindAt.Keys.GroupBy(cell => cell.Y).OrderBy(group => group.Key))
        {
            var xs = row.Select(cell => cell.X).OrderBy(value => value).ToList();
            var start = 0;
            for (var index = 1; index <= xs.Count; ++index)
            {
                if (index < xs.Count && xs[index] == xs[index - 1] + 1 &&
                    kindAt[(xs[index], row.Key)] == kindAt[(xs[start], row.Key)])
                    continue;
                runs.Add((xs[start], row.Key, xs[index - 1] - xs[start] + 1, kindAt[(xs[start], row.Key)]));
                start = index;
            }
        }
        // Stack each solid run on the one below it of the same span.
        var boxes = new List<(int X, int Y, int Width, int Height, bool OneWay)>();
        var open = new Dictionary<(int X, int Width), int>();
        foreach (var run in runs)
        {
            if (!run.OneWay && open.TryGetValue((run.X, run.Width), out var below) &&
                boxes[below].Y + boxes[below].Height == run.Y)
            {
                var grown = boxes[below];
                boxes[below] = (grown.X, grown.Y, grown.Width, grown.Height + 1, grown.OneWay);
                continue;
            }
            if (!run.OneWay) open[(run.X, run.Width)] = boxes.Count;
            boxes.Add((run.X, run.Y, run.Width, 1, run.OneWay));
        }
        var colliders = new List<JsonObject>();
        for (var index = 0; index < boxes.Count; ++index)
        {
            var box = boxes[index];
            // Centered on the cells it covers; a cell is centered on its x, y.
            var centerX = (box.X + (box.Width - 1) / 2.0) * cellSize;
            var centerY = (box.Y + (box.Height - 1) / 2.0) * cellSize;
            var collider = new JsonObject
            {
                ["center"] = Numbers(0, 0, 0),
                ["friction"] = 0.5,
                ["isTrigger"] = false,
                ["layer"] = 0,
                ["restitution"] = 0,
                ["shape"] = "Box",
                ["size"] = Numbers(box.Width, box.Height, 1),
                ["type"] = "Collider",
            };
            if (box.OneWay) collider["oneWay"] = true;
            colliders.Add(new JsonObject
            {
                ["components"] = new JsonArray(
                    (JsonNode)collider,
                    new JsonObject
                    {
                        ["position"] = Numbers(centerX, centerY, 0),
                        ["rotation"] = Numbers(0, 0, 0, 1),
                        ["scale"] = Numbers(cellSize, cellSize, cellSize),
                        ["type"] = "Transform",
                    }),
                ["entityId"] = $"{entityId}/collision/{index + 1}",
                ["name"] = $"Tile collision {index + 1}",
                ["parentEntityId"] = entityId,
            });
        }
        return colliders;
    }
}
