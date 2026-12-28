// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Standalone/GameExport.h"
#include "SagaEngine/Core/Platform/ProcessPaths.h"

#include "SagaEditor/Performance/BuildProfiles.h"
#include "SagaEditor/Play/PlaySourceSnapshot.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <ctime>
#include <fstream>
#include <limits>

namespace SagaEditor
{
namespace
{
DocumentDiagnostic Problem(std::string code, std::string message,
                           std::filesystem::path path = {})
{ return {std::move(code), std::move(message), std::move(path), 0, 0}; }
/// CRC-32 as zip files use it (the reflected 0xEDB88320 polynomial).
class Crc32 final
{
public:
    void Add(const char* data, std::size_t size) noexcept
    {
        static const auto table = []
        {
            std::array<std::uint32_t, 256> values{};
            for (std::uint32_t n = 0; n < 256; ++n)
            {
                std::uint32_t c = n;
                for (int k = 0; k < 8; ++k) c = (c & 1U) ? 0xEDB88320U ^ (c >> 1) : c >> 1;
                values[n] = c;
            }
            return values;
        }();
        for (std::size_t i = 0; i < size; ++i)
            value_ = table[(value_ ^ static_cast<unsigned char>(data[i])) & 0xFFU] ^ (value_ >> 8);
    }
    [[nodiscard]] std::uint32_t Value() const noexcept { return value_ ^ 0xFFFFFFFFU; }

private:
    std::uint32_t value_ = 0xFFFFFFFFU;
};

/// One file in the zip: where its header starts and what the central
/// directory repeats about it.
struct ZipEntry
{
    std::string name;
    std::uint32_t crc = 0;
    std::uint32_t size = 0;
    std::uint32_t offset = 0;
    std::uint32_t mode = 0; ///< Unix permission bits; 0 leaves them to the unpacker.
};

void Put16(std::string& out, std::uint32_t value)
{
    out.push_back(static_cast<char>(value & 0xFFU));
    out.push_back(static_cast<char>((value >> 8) & 0xFFU));
}

void Put32(std::string& out, std::uint32_t value)
{
    Put16(out, value & 0xFFFFU);
    Put16(out, value >> 16);
}

/// The export's moment in the old date format zip headers use.
std::pair<std::uint32_t, std::uint32_t> DosNow()
{
    const auto now = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    const auto year = std::max(local.tm_year + 1900, 1980) - 1980;
    const auto date = static_cast<std::uint32_t>((year << 9) | ((local.tm_mon + 1) << 5) | local.tm_mday);
    const auto time = static_cast<std::uint32_t>((local.tm_hour << 11) | (local.tm_min << 5) |
                                                 (local.tm_sec / 2));
    return {date, time};
}

std::uint32_t UnixMode(const std::filesystem::path& file)
{
    std::error_code error;
    const auto perms = std::filesystem::status(file, error).permissions();
    if (error) return 0100644U;
    return 0100000U | (static_cast<std::uint32_t>(perms) & 0777U);
}
} // namespace

GameZipResult ZipExportedGame(const std::filesystem::path& gameFolder, const std::string& howToPlay,
                              std::function<bool()> cancelled)
{
    namespace fs = std::filesystem;
    GameZipResult result;
    std::error_code error;
    if (gameFolder.empty() || !fs::is_directory(gameFolder, error))
    {
        result.problem = "The exported game's folder is missing.";
        return result;
    }
    const auto folderName = gameFolder.filename().empty()
        ? gameFolder.parent_path().filename() : gameFolder.filename();
    result.zip = (gameFolder.parent_path() / folderName).concat(".zip");
    const auto zipName = SagaEngine::Core::PathToUtf8(result.zip.filename());
    const auto stopped = [&] { return cancelled && cancelled(); };

    // The same order every time, so two exports of the same game list alike.
    std::vector<fs::path> files;
    for (fs::recursive_directory_iterator it(gameFolder, error), end; !error && it != end;
         it.increment(error))
    {
        if (stopped()) { result.problem = "ZIP creation cancelled."; return result; }
        if (it->is_regular_file(error)) files.push_back(it->path());
    }
    if (error)
    {
        result.problem = "Saga could not read the exported game's folder: " + error.message();
        return result;
    }
    std::sort(files.begin(), files.end());
    constexpr auto kLimit = std::numeric_limits<std::uint32_t>::max();
    if (files.size() + 1 >= 0xFFFFU)
    {
        result.problem = "The game has too many files for one zip.";
        return result;
    }

    const auto partial = fs::path(result.zip).concat(".partial-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::ofstream out(partial, std::ios::binary | std::ios::trunc);
    if (!out)
    {
        result.problem = "Saga could not write " + zipName + ".";
        return result;
    }
    const auto [date, time] = DosNow();
    std::vector<ZipEntry> entries;
    std::uint64_t written = 0;
    const auto add = [&](const std::string& name, const auto& feed, std::uint64_t size,
                         std::uint32_t mode) -> bool
    {
        if (size >= kLimit || written >= kLimit) return false;
        ZipEntry entry{name, 0, static_cast<std::uint32_t>(size),
                       static_cast<std::uint32_t>(written), mode};
        // The CRC goes in the header, so the file is read once for it first.
        Crc32 crc;
        if (!feed([&crc](const char* data, std::size_t count) { crc.Add(data, count); }))
            return false;
        entry.crc = crc.Value();
        std::string header;
        Put32(header, 0x04034b50U);
        Put16(header, 20);      // version needed: 2.0
        Put16(header, 0x0800);  // names are UTF-8
        Put16(header, 0);       // stored
        Put16(header, time);
        Put16(header, date);
        Put32(header, entry.crc);
        Put32(header, entry.size);
        Put32(header, entry.size);
        Put16(header, static_cast<std::uint32_t>(name.size()));
        Put16(header, 0);
        header += name;
        out.write(header.data(), static_cast<std::streamsize>(header.size()));
        if (!feed([&out](const char* data, std::size_t count)
                  { out.write(data, static_cast<std::streamsize>(count)); }))
            return false;
        written += header.size() + size;
        entries.push_back(std::move(entry));
        return static_cast<bool>(out);
    };
    const auto fromFile = [&stopped](const fs::path& file)
    {
        return [file, &stopped](const auto& sink)
        {
            std::ifstream input(file, std::ios::binary);
            if (!input) return false;
            std::array<char, 1 << 16> buffer{};
            while (input)
            {
                if (stopped()) return false;
                input.read(buffer.data(), buffer.size());
                if (const auto count = input.gcount(); count > 0)
                    sink(buffer.data(), static_cast<std::size_t>(count));
            }
            return input.eof();
        };
    };
    const std::string root = SagaEngine::Core::GenericPathToUtf8(folderName);
    bool ok = true;
    const std::string instructions = fs::exists(gameFolder / "Data", error) &&
                                     fs::is_directory(gameFolder / "Data", error)
        ? "Data/How to play.txt" : "How to play.txt";
    bool hasHowTo = false;
    for (const auto& file : files)
    {
        const auto relative =
            SagaEngine::Core::GenericPathToUtf8(fs::relative(file, gameFolder, error));
        if (error) { ok = false; break; }
        const std::string name = root + "/" + relative;
        if (relative == instructions) hasHowTo = true;
        const auto size = fs::file_size(file, error);
        if (error || !add(name, fromFile(file), size, UnixMode(file))) { ok = false; break; }
    }
    if (ok && !hasHowTo && !howToPlay.empty())
        ok = add(root + "/" + instructions, [&howToPlay](const auto& sink)
                 { sink(howToPlay.data(), howToPlay.size()); return true; },
                 howToPlay.size(), 0100644U);

    if (ok)
    {
        std::string directory;
        for (const auto& entry : entries)
        {
            Put32(directory, 0x02014b50U);
            Put16(directory, (3U << 8) | 20U); // made on Unix, so the modes count
            Put16(directory, 20);
            Put16(directory, 0x0800);
            Put16(directory, 0);
            Put16(directory, time);
            Put16(directory, date);
            Put32(directory, entry.crc);
            Put32(directory, entry.size);
            Put32(directory, entry.size);
            Put16(directory, static_cast<std::uint32_t>(entry.name.size()));
            Put16(directory, 0);
            Put16(directory, 0);
            Put16(directory, 0);
            Put16(directory, 0);
            Put32(directory, entry.mode << 16);
            Put32(directory, entry.offset);
            directory += entry.name;
        }
        ok = written + directory.size() < kLimit;
        if (ok)
        {
            std::string end;
            Put32(end, 0x06054b50U);
            Put16(end, 0);
            Put16(end, 0);
            Put16(end, static_cast<std::uint32_t>(entries.size()));
            Put16(end, static_cast<std::uint32_t>(entries.size()));
            Put32(end, static_cast<std::uint32_t>(directory.size()));
            Put32(end, static_cast<std::uint32_t>(written));
            Put16(end, 0);
            out.write(directory.data(), static_cast<std::streamsize>(directory.size()));
            out.write(end.data(), static_cast<std::streamsize>(end.size()));
        }
    }
    out.close();
    if (stopped())
    {
        fs::remove(partial, error);
        result.problem = "ZIP creation cancelled.";
        return result;
    }
    if (!ok || !out)
    {
        fs::remove(partial, error);
        result.problem = "Saga could not pack the game into " + zipName +
            ". It may be over 4 GB, or a file could not be read.";
        return result;
    }
    fs::rename(partial, result.zip, error);
    if (error)
    {
        fs::remove(partial, error);
        result.problem = "Saga could not save " + zipName + ".";
    }
    return result;
}

GameExportPlan PlanGameExport(const EditorDocumentWorkspace& workspace,
                              const std::filesystem::path& runtimeExecutable,
                              ScriptAnalysisToolchain toolchain,
                              std::filesystem::path exportsRoot)
{
    GameExportPlan plan;
    const auto* project = workspace.Project();
    if (!project || project->rootPath.empty())
    {
        plan.diagnostics.push_back(Problem("Export.Project.Missing",
            "Open a project before exporting a game."));
        return plan;
    }
    std::error_code error;
    if (runtimeExecutable.empty() || !std::filesystem::is_regular_file(runtimeExecutable, error))
    {
        plan.diagnostics.push_back(Problem("Export.Runtime.Missing",
            "Saga's game runtime is missing. Reinstall Saga, then export again.",
            runtimeExecutable));
        return plan;
    }
    const auto root = SagaEngine::Core::PathFromUtf8(project->rootPath);
    if (exportsRoot.empty()) exportsRoot = DefaultGameExportsRoot();
    if (exportsRoot.empty()) exportsRoot = root / "Build" / "Export";
    const auto profilesPath = root / "BuildProfiles.saga.json";
    if (!std::filesystem::exists(profilesPath, error))
    {
        GameExportSettings settings;
        auto problem = ReadGameExportSettings(root, project->name, settings);
        if (problem.empty()) problem = SaveGameExportSettings(root, settings);
        if (!problem.empty())
        {
            plan.diagnostics.push_back(Problem("Export.Profile.WriteFailed", problem, profilesPath));
            return plan;
        }
    }
    const auto loaded = BuildProfiles::Load(profilesPath, root);
    // A standalone profile when there is one; any declared profile can drive
    // a build, so a project with only measurement profiles still exports.
    const BuildProfileDefinition* standalone = nullptr;
    for (const auto& profile : loaded.document.profiles)
        if (profile.kind == BuildProfileKind::Standalone) { standalone = &profile; break; }
    if (!standalone && !loaded.document.profiles.empty())
        standalone = &loaded.document.profiles.front();
    if (!loaded.succeeded || !standalone)
    {
        plan.diagnostics.push_back(Problem("Export.Profile.Missing",
            loaded.succeeded
                ? "The project's build settings declare no build. Add one with kind "
                  "\"Standalone\" to BuildProfiles.saga.json."
                : "The project's build settings could not be read: " +
                  (loaded.diagnostics.empty() ? std::string("unknown problem")
                                              : loaded.diagnostics.front().message),
            profilesPath));
        return plan;
    }
    const auto [verified, profileProblems] =
        BuildProfiles::CreateBuildInput(loaded.document, standalone->id);
    if (!profileProblems.empty())
    {
        plan.diagnostics.push_back(Problem("Export.Profile.Invalid",
            profileProblems.front().message, profilesPath));
        return plan;
    }
    const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
    auto captured = CapturePlaySourceSnapshot(workspace, "export-" + std::to_string(ticks));
    if (!captured.Succeeded())
    {
        plan.diagnostics = std::move(captured.diagnostics);
        if (plan.diagnostics.empty())
            plan.diagnostics.push_back(Problem("Export.Snapshot.Failed",
                "Saga could not read the project to export it."));
        return plan;
    }
    StandaloneBuildRequest request;
    request.source = std::move(*captured.snapshot);
    // An exported game starts where the project starts, whichever scene is
    // open in the editor.
    if (const auto* start = workspace.StartScene())
        request.source.startSceneId = start->SceneId();
    request.buildProfilesPath = profilesPath;
    request.profileId = verified.profileId;
    request.profileHash = verified.profileHash;
    request.runtimeIdentifier = "host";
    request.runtimeExecutable = runtimeExecutable;
    const auto& options = loaded.document.gameExport;
    request.outputDirectory = GameExportDirectory(exportsRoot,
        options.gameName.empty() ? project->name : options.gameName, options.mode, options.distribution);
    request.launcherName = GameLauncherStem(options, project->name);
    request.exportMode = options.mode;
    request.distribution = options.distribution;
    request.packContent = options.Packed();
    request.server = options.server;
    request.consoleMode = options.ConsoleMode();
    request.identity = ResolveGameIdentity(options, project->name);
    plan.createZip = options.ZipEnabled();
    request.toolchain = std::move(toolchain);
    plan.request = std::move(request);
    return plan;
}

} // namespace SagaEditor
