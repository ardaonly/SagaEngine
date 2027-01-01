// SPDX-License-Identifier: MPL-2.0
using System.Text;

namespace SagaEngine.Scripting;

public sealed partial class ScriptSave
{
    private static readonly UTF8Encoding Utf8 = new(false, true);

    /// <summary>Write a UTF-8 file immediately. The name is local to this game, without folders.</summary>
    [SagaBlock("write text {text} to file {name}", Category = "Game", Code = "Save.WriteText({name}, {text});")]
    public bool WriteText(string name = "notes.txt", string text = "")
    {
        if (files is null || text is null) return false;
        try { return files.WriteFile(name, Utf8.GetBytes(text)); }
        catch (EncoderFallbackException) { return false; }
    }

    /// <summary>Read UTF-8, using the fallback for a missing, unreadable or non-text file.</summary>
    public string ReadText(string name, string fallback = "")
    {
        if (ReadBytes(name) is not { } bytes) return fallback;
        try
        {
            int start = bytes.AsSpan().StartsWith(Encoding.UTF8.Preamble) ? Encoding.UTF8.Preamble.Length : 0;
            return Utf8.GetString(bytes, start, bytes.Length - start);
        }
        catch (DecoderFallbackException) { return fallback; }
    }

    /// <summary>Write a raw byte array without a slot header.</summary>
    public bool WriteBytes(string name, byte[] bytes) => bytes is not null && files?.WriteFile(name, bytes) == true;

    /// <summary>Read an entire file, or null if it cannot be read.</summary>
    public byte[]? ReadBytes(string name) => files?.ReadFile(name);

    /// <summary>Write a standalone JSON document. Requires the JSON package.</summary>
    [SagaBlock("write JSON {value} to file {name}", Category = "Game", Code = "Save.WriteJson({name}, {value});")]
    public bool WriteJson(string name, ScriptJson value) =>
        value is not null && WriteText(name, value.ToText(pretty: true));

    /// <summary>Return a separate JSON document, or null for invalid JSON or an unreadable file.</summary>
    public ScriptJson? ReadJson(string name) => ScriptJsonCodec.ParseText(ReadText(name), out _);

    /// <summary>Replace the working document only after the file has been read and parsed successfully.</summary>
    [SagaBlock("load file {name} into JSON {target}", Category = "Game", Code = "Save.LoadJson({name}, {target});")]
    public bool LoadJson(string name, ScriptJson target) => target is not null && target.Read(ReadText(name));

    /// <summary>Check a named file, separate from numbered slots.</summary>
    [SagaBlock("if file {name} exists", Category = "Game")]
    public bool Exists(string name) => files?.HasFile(name) == true;

    /// <summary>List only this game's named files, in ordinal order.</summary>
    public string[] ListFiles() => files?.Names() ?? [];

    /// <summary>Copy a file. An existing destination is left alone.</summary>
    [SagaBlock("copy file {name} to {destination}", Category = "Game", Code = "Save.Copy({name}, {destination});")]
    public bool Copy(string name = "player.json", string destination = "backup.json") =>
        files is not null && files.ReadFile(name) is { } bytes && files.WriteFile(destination, bytes, overwrite: false);

    /// <summary>Rename a file without overwriting another file.</summary>
    [SagaBlock("rename file {name} to {destination}", Category = "Game", Code = "Save.Rename({name}, {destination});")]
    public bool Rename(string name = "player.json", string destination = "player2.json") =>
        files?.RenameFile(name, destination) == true;

    /// <summary>Permanently remove one named file. Numbered slots are unaffected.</summary>
    [SagaBlock("delete file {name}", Category = "Game", Code = "Save.Delete({name});")]
    public bool Delete(string name) => files?.DeleteFile(name) == true;
}

// Keeping the namespaces separate also keeps slot backups and temporary
// files out of ListFiles. File names must be portable between Windows and Linux.
internal sealed partial class SaveFiles
{
    private string FileFolder => Path.Combine(directory, "files");

    private static bool ValidName(string name)
    {
        if (string.IsNullOrWhiteSpace(name) || name[0] == '.' || name[^1] is '.' or ' ' ||
            name.Any(c => char.IsControl(c) || "<>:\"/\\|?*".Contains(c))) return false;
        var stem = name.Split('.', 2)[0].TrimEnd().ToUpperInvariant();
        return stem is not ("CON" or "PRN" or "AUX" or "NUL" or "CONIN$" or "CONOUT$") &&
            !(stem.Length == 4 && (stem.StartsWith("COM", StringComparison.Ordinal) ||
              stem.StartsWith("LPT", StringComparison.Ordinal)) && "123456789¹²³".Contains(stem[3]));
    }

    private bool SafeFolder() => new DirectoryInfo(directory).LinkTarget is null &&
        new DirectoryInfo(FileFolder).LinkTarget is null;

    private string? FilePath(string name)
    {
        if (!ValidName(name) || !SafeFolder()) return null;
        var file = new FileInfo(Path.Combine(FileFolder, name));
        return file.LinkTarget is null ? file.FullName : null;
    }

    private static bool FileError(Exception ex) => ex is IOException or UnauthorizedAccessException
        or ArgumentException or NotSupportedException;

    internal bool HasFile(string name)
    {
        try { return File.Exists(FilePath(name)); }
        catch (Exception ex) when (FileError(ex)) { return false; }
    }

    internal byte[]? ReadFile(string name)
    {
        try { return FilePath(name) is { } path ? File.ReadAllBytes(path) : null; }
        catch (Exception ex) when (FileError(ex)) { return null; }
    }

    internal bool WriteFile(string name, byte[] bytes, bool overwrite = true)
    {
        string? temporary = null;
        try
        {
            if (FilePath(name) is not { } path) return false;
            Directory.CreateDirectory(FileFolder);
            temporary = Path.Combine(FileFolder, "." + Guid.NewGuid().ToString("N") + ".tmp");
            using (var file = new FileStream(temporary, FileMode.CreateNew, FileAccess.Write, FileShare.None))
            {
                file.Write(bytes);
                file.Flush(flushToDisk: true);
            }
            File.Move(temporary, path, overwrite);
            temporary = null;
            return true;
        }
        catch (Exception ex) when (FileError(ex)) { return false; }
        finally
        {
            if (temporary is not null)
            {
                try { File.Delete(temporary); }
                catch (Exception ex) when (FileError(ex)) { }
            }
        }
    }

    internal string[] Names()
    {
        try
        {
            if (!SafeFolder() || !Directory.Exists(FileFolder)) return [];
            return new DirectoryInfo(FileFolder).EnumerateFiles()
                .Where(file => ValidName(file.Name) && file.LinkTarget is null)
                .Select(file => file.Name).Order(StringComparer.Ordinal).ToArray();
        }
        catch (Exception ex) when (FileError(ex)) { return []; }
    }

    internal bool RenameFile(string name, string destination)
    {
        try
        {
            if (FilePath(name) is not { } from || FilePath(destination) is not { } to) return false;
            File.Move(from, to, overwrite: false);
            return true;
        }
        catch (Exception ex) when (FileError(ex)) { return false; }
    }

    internal bool DeleteFile(string name)
    {
        try
        {
            if (FilePath(name) is not { } path || !File.Exists(path)) return false;
            File.Delete(path);
            return true;
        }
        catch (Exception ex) when (FileError(ex)) { return false; }
    }
}
