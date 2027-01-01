// SPDX-License-Identifier: MPL-2.0
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace SagaEngine.Scripting;

// Format belongs to the engine. Version belongs to the game's own migration code.
internal sealed record SaveDocument(int Format, int Version, Dictionary<string, JsonElement> Values);

// NativeAOT games cannot rely on reflection to serialize the save.
[JsonSerializable(typeof(SaveDocument))]
[JsonSerializable(typeof(double))]
[JsonSerializable(typeof(bool))]
[JsonSerializable(typeof(string))]
internal partial class SaveJson : JsonSerializerContext;

internal sealed partial class SaveFiles(string directory)
{
    private const int Format = 1;
    private const int MaxBytes = 1024 * 1024;
    internal const int MaxKeys = 4096;

    internal static SaveFiles? ForGame(string? assembly, NetRole role)
    {
        if (string.IsNullOrEmpty(assembly) || role == NetRole.Client) return null;
        // Same per-user root as RuntimeUserFiles.h. No script-supplied paths.
        var root = OperatingSystem.IsWindows()
            ? Environment.GetEnvironmentVariable("LOCALAPPDATA")
            : Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData,
                Environment.SpecialFolderOption.DoNotVerify);
        if (string.IsNullOrEmpty(root) || !Path.IsPathFullyQualified(root)) return null;
        var id = Convert.ToHexStringLower(SHA256.HashData(Encoding.UTF8.GetBytes(assembly)));
        return new SaveFiles(Path.Combine(root, "SagaEngine", "Saves", id,
            role == NetRole.Server ? "server" : "solo"));
    }

    internal static bool ValidSlot(int slot) => slot is >= 1 and <= 99;
    internal static bool ValidKey(string key) => !string.IsNullOrWhiteSpace(key) && key.Length <= 128;
    private string PathFor(int slot) => Path.Combine(directory, $"slot-{slot}.json");

    internal bool Exists(int slot) =>
        ValidSlot(slot) && (File.Exists(PathFor(slot)) || File.Exists(PathFor(slot) + ".bak"));

    internal bool Delete(int slot)
    {
        if (!ValidSlot(slot)) return false;
        try
        {
            File.Delete(PathFor(slot) + ".bak");
            File.Delete(PathFor(slot));
            return true;
        }
        catch (DirectoryNotFoundException) { return true; }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return false; }
    }

    private enum State { Missing, Valid, Corrupt, Unsupported }

    private static State Read(string path, out SaveDocument? document)
    {
        document = null;
        try
        {
            using var file = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read | FileShare.Delete);
            if (file.Length > MaxBytes) return State.Corrupt;
            var data = JsonSerializer.Deserialize(file, SaveJson.Default.SaveDocument);
            if (data is null || data.Format < 1) return State.Corrupt;
            if (data.Format != Format) return State.Unsupported;
            if (data.Version < 0 || data.Values is null || data.Values.Count > MaxKeys ||
                data.Values.Keys.Any(key => !ValidKey(key))) return State.Corrupt;
            document = data;
            return State.Valid;
        }
        catch (Exception e) when (e is FileNotFoundException or DirectoryNotFoundException) { return State.Missing; }
        catch (JsonException) { return State.Corrupt; }
    }

    // An unused slot opens empty. A damaged or newer save must never look empty.
    internal bool Load(int slot, out SaveDocument? document, out bool recovered)
    {
        recovered = false;
        document = null;
        if (!ValidSlot(slot)) return false;
        try
        {
            var path = PathFor(slot);
            var current = Read(path, out document);
            if (current == State.Valid) return true;
            if (current == State.Unsupported) return false;
            var backup = Read(path + ".bak", out document);
            recovered = backup == State.Valid;
            return recovered || (current == State.Missing && backup == State.Missing);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return false; }
    }

    internal bool Write(int slot, int version, Dictionary<string, JsonElement> values)
    {
        if (!ValidSlot(slot)) return false;
        var path = PathFor(slot);
        var temporary = path + "." + Guid.NewGuid().ToString("N") + ".tmp";
        try
        {
            Directory.CreateDirectory(directory);
            using (var file = new FileStream(temporary, FileMode.CreateNew, FileAccess.Write, FileShare.None))
            {
                JsonSerializer.Serialize(file, new SaveDocument(Format, version, values), SaveJson.Default.SaveDocument);
                if (file.Length > MaxBytes) return false;
                file.Flush(flushToDisk: true);
            }

            // Only a valid primary may replace the last good backup.
            var current = Read(path, out _);
            if (current == State.Unsupported) return false;
            if (current == State.Valid)
                File.Replace(temporary, path, path + ".bak");
            else
                File.Move(temporary, path, overwrite: true);
            return true;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or JsonException) { return false; }
        finally
        {
            try { File.Delete(temporary); }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
        }
    }
}
