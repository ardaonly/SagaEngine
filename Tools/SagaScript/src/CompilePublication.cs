// SPDX-License-Identifier: MPL-2.0

namespace SagaScript;

// Only files owned by the compiler participate. The output directories may be
// shared with other tools, or be the same directory.
internal sealed class CompilePublication : IDisposable
{
    private readonly SagaScriptCompileRequest request;
    private readonly List<FileStream> locks = new();
    private readonly List<string> scratch = new();
    private bool preserveBackups;

    public string Manifests { get; }
    public string Artifacts { get; }

    public CompilePublication(SagaScriptCompileRequest request)
    {
        this.request = request;
        var paths = new[] { request.ManifestOutputDirectory, request.ArtifactOutputDirectory };
        var comparer = OperatingSystem.IsWindows() ? StringComparer.OrdinalIgnoreCase : StringComparer.Ordinal;
        try
        {
            foreach (var path in paths.Select(p => Path.TrimEndingDirectorySeparator(Path.GetFullPath(p)))
                         .Distinct(comparer).OrderBy(p => p, comparer))
            {
                Directory.CreateDirectory(path);
                locks.Add(new FileStream(Path.Combine(path, ".sagascript.lock"),
                    FileMode.OpenOrCreate, FileAccess.ReadWrite, FileShare.None, 1, FileOptions.DeleteOnClose));
            }
            Manifests = Stage(request.ManifestOutputDirectory);
            Artifacts = Stage(request.ArtifactOutputDirectory);
        }
        catch
        {
            Dispose();
            throw;
        }
    }

    private string Stage(string directory)
    {
        var path = Path.Combine(directory, $".compile-{Guid.NewGuid():N}");
        Directory.CreateDirectory(path);
        scratch.Add(path);
        return path;
    }

    public void Commit(bool success)
    {
        var undo = new Stack<(string Target, string? Backup)>();
        void Publish(string source, string directory, string name, bool remove = false)
        {
            var file = Path.Combine(source, name);
            var target = Path.Combine(directory, name);
            var backup = File.Exists(target) ? file + ".previous" : null;
            if (backup is not null) File.Copy(target, backup);
            if (remove) File.Delete(target);
            else File.Move(file, target, overwrite: true);
            undo.Push((target, backup));
        }

        try
        {
            foreach (var extension in new[] { ".scripts.dll", ".scripts.pdb", ".scripts.runtimeconfig.json" })
                Publish(Artifacts, request.ArtifactOutputDirectory, request.AssemblyName + extension, !success);
            Publish(Artifacts, request.ArtifactOutputDirectory, "SagaScript.RuntimeBridge.dll", !success);
            foreach (var name in new[] { "script_bindings.json", "script_capabilities.json",
                         "script_artifacts.json", "artifact_manifest.scripts.json", "sagascript_diagnostics.json" })
                Publish(Manifests, request.ManifestOutputDirectory, name);
        }
        catch (Exception failure)
        {
            var errors = new List<Exception> { failure };
            while (undo.TryPop(out var item))
            {
                try
                {
                    if (item.Backup is null) File.Delete(item.Target);
                    else File.Move(item.Backup, item.Target, overwrite: true);
                }
                catch (Exception rollbackError) { errors.Add(rollbackError); }
            }
            if (errors.Count == 1) throw;
            preserveBackups = true;
            throw new AggregateException($"Rollback incomplete. Retained {Manifests} and {Artifacts}.", errors);
        }
    }

    public void Dispose()
    {
        try
        {
            if (!preserveBackups)
                foreach (var directory in scratch)
                    if (Directory.Exists(directory)) Directory.Delete(directory, recursive: true);
        }
        finally
        {
            foreach (var handle in locks) handle.Dispose();
        }
    }
}
