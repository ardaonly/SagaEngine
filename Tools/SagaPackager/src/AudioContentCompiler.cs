// SPDX-License-Identifier: MPL-2.0

using System.Text.Json;
using System.Text.Json.Nodes;
using SagaProjectKit.Core;

namespace SagaPackager;

/// <summary>
/// Checks the project's sound banks and publishes them with every clip they
/// play as one runtime.audio-set. A bank is the JSON file the engine's sound
/// engine reads (Engine/Source/Runtime/Audio/README.md): event names mapped to
/// clips beside it. The published copy keeps the bank and its clips in the
/// same folders relative to each other, so the runtime loads it unchanged.
/// </summary>
internal static class AudioContentCompiler
{
    private const string ToolVersion = PackageCompatibility.RuntimeVersion;
    public const string ArtifactId = "audio.banks";
    private static readonly HashSet<string> ClipExtensions =
        new(StringComparer.OrdinalIgnoreCase) { ".wav", ".ogg", ".flac", ".mp3" };

    private sealed record AudioFile(string SourcePath, string ProjectRelativePath, string Hash);

    public static JsonObject? Compile(ProjectLoadResult load, string outputRoot,
        List<ProjectDiagnostic> diagnostics)
    {
        var manifest = load.Manifest!;
        if (manifest.AudioBanks.Count == 0) return null;
        var errors = diagnostics.Count(item => item.Severity == "Error");
        var banks = new List<(string Id, AudioFile Resource)>();
        var clips = new SortedDictionary<string, AudioFile>(StringComparer.Ordinal);
        var events = new SortedSet<string>(StringComparer.Ordinal);
        foreach (var reference in manifest.AudioBanks.OrderBy(item => item.Id, StringComparer.Ordinal))
        {
            if (reference.Kind != "audio-bank")
            {
                diagnostics.Add(Error("Audio.Source.KindUnsupported", reference.Path,
                    $"Unsupported sound source kind: {reference.Kind}. Use audio-bank."));
                continue;
            }
            var bankPath = Path.Combine(load.ProjectRoot, reference.Path);
            if (!File.Exists(bankPath)) continue; // The project loader reports the missing file.
            var bank = Resource(load.ProjectRoot, reference.Path);
            banks.Add((reference.Id, bank));
            ReadBank(load.ProjectRoot, reference.Path, bankPath, clips, events, diagnostics);
        }
        if (diagnostics.Count(item => item.Severity == "Error") > errors) return null;

        var resources = banks.Select(item => item.Resource).Concat(clips.Values).ToArray();
        var aggregateDescriptor = new JsonObject
        {
            ["projectId"] = manifest.ProjectId,
            ["sources"] = new JsonArray(resources.Select(item => (JsonNode)new JsonObject
            {
                ["hash"] = item.Hash,
                ["path"] = item.ProjectRelativePath,
            }).ToArray()),
            ["tool"] = "sagapack",
            ["toolVersion"] = ToolVersion,
        };
        var aggregateHash = CanonicalJson.Hash(CanonicalJson.Serialize(aggregateDescriptor));
        var generationId = aggregateHash[7..];
        if (!Publish(outputRoot, generationId, resources, diagnostics)) return null;
        string Published(AudioFile item) =>
            $"audio/generations/{GenerationPaths.DirectoryName(generationId)}/resources/{item.ProjectRelativePath}";
        var payload = new JsonObject
        {
            ["aggregateManifestHash"] = aggregateHash,
            ["banks"] = new JsonArray(banks.Select(item => (JsonNode)new JsonObject
            {
                ["bankId"] = item.Id,
                ["hash"] = item.Resource.Hash,
                ["path"] = Published(item.Resource),
            }).ToArray()),
            ["clips"] = new JsonArray(clips.Values.Select(item => (JsonNode)new JsonObject
            {
                ["hash"] = item.Hash,
                ["path"] = Published(item),
            }).ToArray()),
            ["events"] = new JsonArray(events.Select(item => (JsonNode)JsonValue.Create(item)!).ToArray()),
            ["schemaVersion"] = 1,
            ["tool"] = new JsonObject { ["name"] = "sagapack", ["version"] = ToolVersion },
        };
        return new JsonObject
        {
            ["artifactId"] = ArtifactId,
            ["artifactType"] = "runtime.audio-set",
            ["contentHash"] = CanonicalJson.Hash(CanonicalJson.Serialize(payload)),
            ["cooker"] = new JsonObject { ["name"] = "sagapack", ["version"] = ToolVersion },
            ["dependencies"] = new JsonArray(),
            ["payload"] = payload,
            ["provenance"] = null,
            ["schemaVersion"] = 1,
            ["sourceHash"] = aggregateHash,
        };
    }

    private static AudioFile Resource(string projectRoot, string relative)
    {
        var normalized = ProjectLoader.Normalize(relative);
        return new AudioFile(Path.Combine(projectRoot, normalized), normalized,
            CanonicalJson.HashFile(Path.Combine(projectRoot, normalized)));
    }

    /// Reads the events of one bank and adds the clips they play.
    private static void ReadBank(string projectRoot, string bankRelative, string bankPath,
        SortedDictionary<string, AudioFile> clips, SortedSet<string> events,
        List<ProjectDiagnostic> diagnostics)
    {
        JsonDocument document;
        try
        {
            document = JsonDocument.Parse(File.ReadAllBytes(bankPath));
        }
        catch (JsonException exception)
        {
            diagnostics.Add(Error("Audio.Bank.ParseFailed", bankRelative, exception.Message));
            return;
        }
        using (document)
        {
            var root = document.RootElement;
            if (root.ValueKind != JsonValueKind.Object ||
                !root.TryGetProperty("version", out var version) || version.ValueKind != JsonValueKind.Number ||
                version.GetInt32() is not (1 or 2) ||
                !root.TryGetProperty("events", out var list) || list.ValueKind != JsonValueKind.Object)
            {
                diagnostics.Add(Error("Audio.Bank.Invalid", bankRelative,
                    "A sound bank needs version 1 or 2 and an events object."));
                return;
            }
            var bankDirectory = ProjectLoader.Normalize(Path.GetDirectoryName(ProjectLoader.Normalize(bankRelative)) ?? "");
            foreach (var item in list.EnumerateObject())
            {
                if (string.IsNullOrWhiteSpace(item.Name) || !events.Add(item.Name))
                    diagnostics.Add(Error("Audio.Event.Duplicate", bankRelative + "#" + item.Name,
                        "Sound event names must be unique across the project's banks."));
                if (item.Value.ValueKind != JsonValueKind.Object ||
                    !item.Value.TryGetProperty("clips", out var clipList) ||
                    clipList.ValueKind != JsonValueKind.Array || clipList.GetArrayLength() == 0)
                {
                    diagnostics.Add(Error("Audio.Event.ClipsMissing", bankRelative + "#" + item.Name,
                        "A sound event needs a list of clips."));
                    continue;
                }
                foreach (var clip in clipList.EnumerateArray())
                {
                    var name = clip.ValueKind == JsonValueKind.String ? clip.GetString() ?? "" : "";
                    var relative = ProjectLoader.Normalize(bankDirectory.Length == 0 ? name : bankDirectory + "/" + name);
                    if (name.Length == 0 || !ProjectLoader.IsProjectRelative(name) ||
                        !ClipExtensions.Contains(Path.GetExtension(name)))
                    {
                        diagnostics.Add(Error("Audio.Clip.Invalid", bankRelative + "#" + item.Name,
                            "A clip is a .wav, .ogg, .flac or .mp3 file in the bank's folder or below it."));
                        continue;
                    }
                    if (!File.Exists(Path.Combine(projectRoot, relative)))
                    {
                        diagnostics.Add(Error("Audio.Clip.Missing", relative,
                            $"Sound event '{item.Name}' plays a clip that does not exist."));
                        continue;
                    }
                    if (!clips.ContainsKey(relative)) clips[relative] = Resource(projectRoot, relative);
                }
            }
        }
    }

    /// Copies the bank files and clips into an immutable generation folder.
    private static bool Publish(string outputRoot, string generationId, IReadOnlyList<AudioFile> resources,
        List<ProjectDiagnostic> diagnostics)
    {
        var audioRoot = Path.Combine(Path.GetFullPath(outputRoot), "audio");
        var destination = Path.Combine(audioRoot, "generations", GenerationPaths.DirectoryName(generationId));
        var staging = Path.Combine(audioRoot, ".staging", Guid.NewGuid().ToString("N"));
        try
        {
            if (Directory.Exists(destination))
            {
                foreach (var resource in resources)
                {
                    var existing = Path.Combine(destination, "resources", resource.ProjectRelativePath);
                    if (!File.Exists(existing) || CanonicalJson.HashFile(existing) != resource.Hash)
                        throw new InvalidDataException("Existing sound generation does not match its file hashes.");
                }
                return true;
            }
            foreach (var resource in resources)
            {
                var published = Path.Combine(staging, "resources", resource.ProjectRelativePath);
                Directory.CreateDirectory(Path.GetDirectoryName(published)!);
                File.Copy(resource.SourcePath, published);
            }
            Directory.CreateDirectory(Path.GetDirectoryName(destination)!);
            Directory.Move(staging, destination);
            return true;
        }
        catch (Exception exception) when (exception is IOException or UnauthorizedAccessException or InvalidDataException)
        {
            diagnostics.Add(Error("Audio.Publish.GenerationFailed", outputRoot, exception.Message));
            return false;
        }
        finally
        {
            if (Directory.Exists(staging)) Directory.Delete(staging, recursive: true);
        }
    }

    private static ProjectDiagnostic Error(string code, string path, string message) => new()
    {
        Code = code,
        Path = path.Replace('\\', '/'),
        Message = message,
    };
}
