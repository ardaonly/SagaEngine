// SPDX-License-Identifier: MPL-2.0

using System.Text.Json;
using System.Text.Json.Nodes;

namespace SagaPackager;

/// A Tilemap component holds a grid of tiles on its object's X/Y plane, the
/// plane a 2D scene is drawn on. The runtime has no tilemap of its own: the
/// compiled scene holds one object under the tilemap's object for each cell,
/// with the cell's place, its tile's mesh and, for a solid tile, a box
/// collider. The editor's rules for the component are the same
/// (Engine/Source/Editor/EditorAuthoring/Public/SagaEditor/SceneEditing/Tilemap.h).
internal static partial class ContentCompiler
{
    private const int TilemapCellLimit = 100000;

    private sealed record TilemapTile(string Name, string MeshId, string MaterialId, bool Solid);

    /// Checks a Tilemap component and returns the objects its cells become,
    /// or none when it breaks the rules.
    private static List<JsonObject> CompileTilemap(JsonElement component, string entityId,
        List<(JsonObject Document, ContentCompileArtifact Entry)> artifacts, Dictionary<string, string> assetHashes,
        List<SagaProjectKit.Core.ProjectDiagnostic> diagnostics)
    {
        var subject = entityId + "#Tilemap";
        var errors = diagnostics.Count;
        RejectUnknown(component, subject, ["type", "cellSize", "tiles", "cells"], diagnostics);
        var cellSize = Number(component, "cellSize", entityId, diagnostics);
        if (!(cellSize > 0))
            diagnostics.Add(Error("Scene.Component.TilemapInvalid", subject, "Tilemap requires cellSize > 0."));
        var tiles = new Dictionary<string, TilemapTile>(StringComparer.Ordinal);
        if (!component.TryGetProperty("tiles", out var tileArray) || tileArray.ValueKind != JsonValueKind.Array)
            diagnostics.Add(Error("Scene.Component.TilemapInvalid", subject, "Tilemap requires a tiles array."));
        else
            foreach (var tile in tileArray.EnumerateArray())
            {
                RejectUnknown(tile, subject + "#tile", ["tileId", "name", "meshAssetId", "materialAssetId", "solid"],
                    diagnostics);
                var tileId = String(tile, "tileId", subject, diagnostics);
                var name = String(tile, "name", subject, diagnostics);
                var meshId = String(tile, "meshAssetId", subject, diagnostics);
                var materialId = String(tile, "materialAssetId", subject, diagnostics);
                if (!tile.TryGetProperty("solid", out var solid) || solid.ValueKind is not (JsonValueKind.True or JsonValueKind.False))
                {
                    diagnostics.Add(Error("Scene.Component.TilemapInvalid", subject, "Each tile requires solid true or false."));
                    continue;
                }
                if (tileId.Length == 0) continue;
                if (!tiles.TryAdd(tileId, new TilemapTile(name, meshId, materialId, solid.GetBoolean())))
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
            // A solid cell is a static box as big as the cell; its size is
            // scaled by the cell's transform as every collider's is.
            if (tile.Solid)
                components.Add(new JsonObject
                {
                    ["center"] = Numbers(0, 0, 0),
                    ["friction"] = 0.5,
                    ["isTrigger"] = false,
                    ["layer"] = 0,
                    ["restitution"] = 0,
                    ["shape"] = "Box",
                    ["size"] = Numbers(1, 1, 1),
                    ["type"] = "Collider",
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
        return generated;
    }
}
