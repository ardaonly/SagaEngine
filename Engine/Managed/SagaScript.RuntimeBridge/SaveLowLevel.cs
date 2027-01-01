// SPDX-License-Identifier: MPL-2.0
using System.Text.Json;

namespace SagaEngine.Scripting;

/// <summary>More control over the active save slot, reached as SaveData.</summary>
public sealed class ScriptSaveData
{
    private readonly ScriptSave save;
    internal ScriptSaveData(ScriptSave save) => this.save = save;

    /// <summary>The game's own data version, initially zero. Change it after migrating old values.</summary>
    public int Version => save.Version;

    /// <summary>Whether the last load used the backup because the main file was missing or damaged.</summary>
    [SagaBlock("if this save came from a backup", Category = "Game", Level = BlockLevel.Low)]
    public bool WasRecovered() => save.Recovered;

    /// <summary>Set the game's data version for the next commit.</summary>
    [SagaBlock("set save data version to {version}", Category = "Game", Level = BlockLevel.Low,
        Code = "SaveData.SetVersion({version});")]
    public bool SetVersion(int version = 1) => save.ChangeVersion(version);

    /// <summary>Store a custom JSON object, array or scalar without giving scripts file access.</summary>
    public bool SetJson(string key, string json)
    {
        if (json is null || json.Length > 65536) return false;
        try
        {
            return save.Put(key, JsonElement.Parse(json, new JsonDocumentOptions { MaxDepth = 32 }));
        }
        catch (JsonException) { return false; }
    }

    /// <summary>Read the JSON representation of a value or the fallback if absent.</summary>
    public string GetJson(string key, string fallback = "null")
    {
        var value = save.Value(key);
        return value.ValueKind == JsonValueKind.Undefined ? fallback : value.GetRawText();
    }

    /// <summary>Write a snapshot in the background. Returns false if another write is still running.</summary>
    public Task<bool> CommitAsync() => save.WriteAsync();
}
