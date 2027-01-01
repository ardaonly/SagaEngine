// SPDX-License-Identifier: MPL-2.0
using System.Text.Json;

namespace SagaEngine.Scripting;

/// <summary>
/// Progress shared by this game's behaviors across scenes. Slot 1 opens on
/// first use. Only an offline game or the server can access its own saves.
/// </summary>
public sealed partial class ScriptSave
{
    private readonly SharedValues shared;
    private readonly SaveFiles? files;
    private readonly object sync = new();
    private Dictionary<string, JsonElement> values = new(StringComparer.Ordinal);
    private int slot = 1;
    private int version;
    private bool opened;
    private bool recovered;
    private bool dirty;
    private Task<bool>? pending;
    private long interval;
    private long nextSave;

    internal ScriptSave(SharedValues shared, SaveFiles? files)
    {
        this.shared = shared;
        this.files = files;
        Data = new ScriptSaveData(this);
    }

    internal ScriptSaveData Data { get; }

    /// <summary>The slot that Commit writes to.</summary>
    public int Slot { get { lock (sync) return slot; } }

    /// <summary>Whether a slot has been written to disk.</summary>
    [SagaBlock("if save slot {slot} exists", Category = "Game")]
    public bool Exists(int slot = 1)
    {
        lock (sync)
        {
            WaitForWrite();
            return files?.Exists(slot) == true;
        }
    }

    /// <summary>Open a slot, replacing uncommitted changes. An unused slot opens empty.</summary>
    [SagaBlock("load save slot {slot}", Category = "Game", Code = "Save.Load({slot});",
        Description = "Opens that slot for reading and saving. An unused slot starts empty. Unsaved changes are lost.")]
    public bool Load(int slot = 1)
    {
        lock (sync)
        {
            WaitForWrite();
            if (files is null || !files.Load(slot, out var document, out var backup)) return false;
            this.slot = slot;
            values = document?.Values ?? new(StringComparer.Ordinal);
            version = document?.Version ?? 0;
            recovered = backup;
            opened = true;
            dirty = false;
            return true;
        }
    }

    private bool Open() => opened || Load(slot);

    /// <summary>Stage a number. Commit writes the changes to disk.</summary>
    [SagaBlock("save {~} {value} as {key}", Category = "Game", Family = "save", Choice = "number",
        Code = "Save.Set({key}, {value});", Description = "Keeps a number until you write the save to disk.")]
    public bool Set(string key = "coins", double value = 0) => double.IsFinite(value) &&
        Put(key, JsonSerializer.SerializeToElement(value, SaveJson.Default.Double));

    /// <summary>Stage a yes or no value.</summary>
    [SagaBlock("save {~} {value} as {key}", Category = "Game", Family = "save", Choice = "yes or no",
        Code = "Save.Set({key}, {value});")]
    public bool Set(string key, bool value) => Put(key, JsonSerializer.SerializeToElement(value, SaveJson.Default.Boolean));

    /// <summary>Stage text.</summary>
    [SagaBlock("save {~} {value} as {key}", Category = "Game", Family = "save", Choice = "text",
        Code = "Save.Set({key}, {value});")]
    public bool Set(string key, string value) => value is { Length: <= 65536 } &&
        Put(key, JsonSerializer.SerializeToElement(value, SaveJson.Default.String));

    internal bool Put(string key, JsonElement value)
    {
        lock (sync)
        {
            if (!SaveFiles.ValidKey(key) || !Open()) return false;
            if (values.TryGetValue(key, out var old))
            {
                if (JsonElement.DeepEquals(old, value)) return true;
            }
            else if (values.Count >= SaveFiles.MaxKeys) return false;
            values[key] = value;
            dirty = true;
            return true;
        }
    }

    internal JsonElement Value(string key)
    {
        lock (sync) return SaveFiles.ValidKey(key) && Open() ? values.GetValueOrDefault(key) : default;
    }

    /// <summary>Whether the active slot contains this key, including staged changes.</summary>
    [SagaBlock("if the save has {key}", Category = "Game")]
    public bool Has(string key = "coins") => Value(key).ValueKind != JsonValueKind.Undefined;

    /// <summary>Read a whole number, using the fallback for a missing or incompatible value.</summary>
    public int Get(string key, int fallback)
    {
        var value = Value(key);
        return value.ValueKind == JsonValueKind.Number && value.TryGetInt32(out var number) ? number : fallback;
    }

    /// <summary>Read a number, using the fallback for a missing or incompatible value.</summary>
    public double Get(string key, double fallback)
    {
        var value = Value(key);
        return value.ValueKind == JsonValueKind.Number && value.TryGetDouble(out var number) && double.IsFinite(number)
            ? number : fallback;
    }

    /// <summary>Read a game number.</summary>
    public float Get(string key, float fallback)
    {
        var number = (float)Get(key, (double)fallback);
        return float.IsFinite(number) ? number : fallback;
    }

    /// <summary>Read a yes or no value.</summary>
    public bool Get(string key, bool fallback) => Value(key).ValueKind switch
    {
        JsonValueKind.True => true,
        JsonValueKind.False => false,
        _ => fallback,
    };

    /// <summary>Read text.</summary>
    public string Get(string key, string fallback)
    {
        var value = Value(key);
        return value.ValueKind == JsonValueKind.String ? value.GetString()! : fallback;
    }

    /// <summary>Copy a game number into the active slot.</summary>
    [SagaBlock("save game number {name}", Category = "Game", Code = "Save.StoreNumber({name});",
        Description = "Copies the game number into the save. Write the save to disk to keep it after the game closes.")]
    public bool StoreNumber(string name = "coins") => SaveFiles.ValidKey(name) && Set(name, shared.Get(name));

    /// <summary>Restore a game number. A missing value leaves the number alone.</summary>
    [SagaBlock("restore game number {name}", Category = "Game", Code = "Save.RestoreNumber({name});")]
    public bool RestoreNumber(string name = "coins")
    {
        var number = Get(name, float.NaN);
        if (!float.IsFinite(number) || name.StartsWith(SharedValues.ScorePrefix, StringComparison.Ordinal)) return false;
        shared.Set(name, number);
        return true;
    }

    /// <summary>Remove a key from the active slot. Commit to keep the change.</summary>
    [SagaBlock("forget {key} in the save", Category = "Game", Code = "Save.Remove({key});")]
    public bool Remove(string key = "coins")
    {
        lock (sync)
        {
            if (!SaveFiles.ValidKey(key) || !Open() || !values.Remove(key)) return false;
            dirty = true;
            return true;
        }
    }

    /// <summary>Write the active slot to disk.</summary>
    [SagaBlock("write save to disk", Category = "Game", Code = "Save.Commit();")]
    public bool Commit()
    {
        lock (sync) return Commit(slot);
    }

    /// <summary>Write the current values to this slot and make it active on success.</summary>
    [SagaBlock("write save to slot {slot}", Category = "Game", Code = "Save.Commit({slot});")]
    public bool Commit(int slot = 1)
    {
        lock (sync)
        {
            WaitForWrite();
            if (files is null || !Open() || !files.Write(slot, version, values)) return false;
            this.slot = slot;
            dirty = false;
            return true;
        }
    }

    /// <summary>Permanently delete a slot and its backup. The active slot stays open but empty if deleted.</summary>
    [SagaBlock("delete save slot {slot}", Category = "Game", Code = "Save.Delete({slot});",
        Description = "Permanently deletes this slot and its backup, including changes waiting for autosave.")]
    public bool Delete(int slot = 1)
    {
        lock (sync)
        {
            WaitForWrite();
            if (files is null || !files.Delete(slot)) return false;
            if (slot == this.slot)
            {
                values.Clear();
                version = 0;
                dirty = recovered = false;
                opened = true;
            }
            return true;
        }
    }

    /// <summary>Save changed values periodically and on normal shutdown. Zero turns autosave off.</summary>
    [SagaBlock("auto save every {seconds} seconds", Category = "Game",
        Description = "Writes changed values in the background and when the game closes. Zero turns it off.")]
    public void AutoSave(float seconds = 30)
    {
        lock (sync)
        {
            interval = float.IsFinite(seconds) && seconds > 0 ? (long)(Math.Clamp(seconds, 1, 86400) * 1000) : 0;
            nextSave = Environment.TickCount64 + interval;
        }
    }

    internal int Version { get { lock (sync) return Open() ? version : 0; } }
    internal bool Recovered { get { lock (sync) return Open() && recovered; } }

    internal bool ChangeVersion(int value)
    {
        lock (sync)
        {
            if (value < 0 || !Open()) return false;
            dirty |= value != version;
            version = value;
            return true;
        }
    }

    // The worker owns an immutable snapshot. Synchronous operations wait for
    // it so that an older write cannot resurrect a deleted or replaced slot.
    internal Task<bool> WriteAsync()
    {
        lock (sync)
        {
            if (files is null || !Open() || pending is { IsCompleted: false }) return Task.FromResult(false);
            WaitForWrite();
            var snapshot = new Dictionary<string, JsonElement>(values, StringComparer.Ordinal);
            var target = slot;
            var revision = version;
            dirty = false;
            return pending = Task.Run(() => files.Write(target, revision, snapshot));
        }
    }

    private void WaitForWrite()
    {
        if (pending is null) return;
        if (!pending.GetAwaiter().GetResult()) dirty = true;
        pending = null;
    }

    internal void CheckAutoSave()
    {
        if (interval == 0 || Environment.TickCount64 < nextSave) return;
        lock (sync)
        {
            if (pending is { IsCompleted: false }) return;
            WaitForWrite();
            nextSave = Environment.TickCount64 + interval;
            if (dirty) _ = WriteAsync();
        }
    }

    internal void FinishSaving()
    {
        lock (sync)
        {
            WaitForWrite();
            if (interval > 0 && dirty) Commit();
        }
    }
}
