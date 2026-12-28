// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Standalone/GameExportSettings.h"
#include "GameExecutableResources.h"
#include "SagaEditor/Documents/Document.h"
#include "SagaEngine/Core/Platform/ProcessPaths.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <utility>

namespace SagaEditor
{
namespace
{
namespace fs = std::filesystem;
using SagaEngine::Core::PathFromUtf8;
using SagaEngine::Core::PathToUtf8;

bool InvalidByte(unsigned char c)
{
    return c < 32 || std::string_view("<>:\"/\\|?*").find(c) != std::string_view::npos;
}

std::string Lower(std::string name)
{
    for (char& c : name)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return name;
}

bool PortableName(const std::string& name)
{
    if (name.empty() || name.size() > 128 || name.front() == ' ' || name.front() == '.' ||
        name.back() == '.' || name.back() == ' ' ||
        std::any_of(name.begin(), name.end(), InvalidByte)) return false;
    auto stem = Lower(name.substr(0, name.find('.')));
    while (!stem.empty() && stem.back() == ' ') stem.pop_back();
    return stem != "con" && stem != "prn" && stem != "aux" && stem != "nul" &&
        !(stem.size() == 4 && (stem.starts_with("com") || stem.starts_with("lpt")) &&
          stem.back() >= '0' && stem.back() <= '9');
}

std::string ReadProfiles(const fs::path& root, BuildProfilesDocument& document)
{
    const auto path = root / "BuildProfiles.saga.json";
    std::error_code error;
    const auto status = fs::symlink_status(path, error);
    if (status.type() == fs::file_type::not_found)
    {
        document = {};
        document.canonicalJson =
            R"({"schemaVersion":1,"profiles":[{"id":"standalone","kind":"Standalone"}]})";
        return {};
    }
    if (error || !fs::is_regular_file(status))
        return "BuildProfiles.saga.json must be a regular project file.";
    auto loaded = BuildProfiles::Load(path, root);
    if (!loaded.succeeded)
        return loaded.diagnostics.empty() ? "Could not read the build profiles."
                                          : loaded.diagnostics.front().message;
    document = std::move(loaded.document);
    return {};
}
} // namespace

fs::path DefaultGameExportsRoot()
{
#ifdef _WIN32
    wchar_t* home = nullptr;
    std::size_t length = 0;
    if (_wdupenv_s(&home, &length, L"USERPROFILE") != 0 || !home) return {};
    const fs::path root(home);
    std::free(home);
    return root.empty() ? fs::path{} : root / "Saga Exports";
#else
    const char* home = std::getenv("HOME");
    if (!home || !*home) return {};
    return PathFromUtf8(home) / "Saga Exports";
#endif
}

fs::path GameExportDirectory(const fs::path& exportsRoot, const std::string& gameName,
                             GameExportMode mode, GameDistribution distribution)
{
    std::string folder = gameName;
    std::replace_if(folder.begin(), folder.end(), InvalidByte, '-');
    if (!PortableName(folder)) folder = "Game";
    if (distribution == GameDistribution::GameAndServer) folder += " (Host)";
    if (distribution == GameDistribution::DedicatedServer) folder += " (Server)";
    if (distribution == GameDistribution::Client) folder += " (Client)";
    if (mode == GameExportMode::Development) folder += " (Dev)";
    return exportsRoot / PathFromUtf8(folder);
}

std::string GameLauncherStem(const GameExportOptions& options, const std::string& projectName)
{
#ifdef _WIN32
    if (options.launcherName.empty())
    {
        auto name = options.gameName.empty() ? PathToUtf8(GameExportDirectory({}, projectName))
                                             : options.gameName;
        if (options.distribution == GameDistribution::DedicatedServer) name += " Server";
        return name;
    }
#else
    (void)projectName;
    if (options.launcherName.empty() && options.distribution == GameDistribution::DedicatedServer)
        return "start-server";
#endif
    return options.launcherName;
}

fs::path GameLauncherFile(const std::string& name)
{
    if (name.empty())
    {
#ifdef _WIN32
        return "Game.exe";
#else
        return "run";
#endif
    }
    const auto lower = Lower(name);
#ifndef _WIN32
    if (lower == "data") return {};
#endif
    if (!PortableName(name) || lower == "join" || lower == "server" || lower == "bin" ||
        lower == "project" || lower == "runtime" || lower == "how to play.txt" ||
        lower.ends_with(".saga.json") || lower.ends_with(".cmd") || lower.ends_with(".exe"))
        return {};
#ifdef _WIN32
    return PathFromUtf8(name + ".exe");
#else
    return PathFromUtf8(name);
#endif
}

GameIdentity ResolveGameIdentity(const GameExportOptions& options, const std::string& projectName)
{
    auto identity = options.identity;
    if (identity.title.empty())
        identity.title = options.gameName.empty() ? projectName : options.gameName;
    return identity;
}

std::string CheckGameExportSettings(const GameExportSettings& settings)
{
    if (!settings.options.server.Valid() || !*DistributionName(settings.options.distribution))
        return "Choose a valid distribution and server settings.";
    if (!PortableName(settings.options.gameName))
        return "Choose a valid game folder name without path separators or reserved characters.";
    if (!GameExportOptions::ValidConsoleMode(settings.options.consoleMode) ||
        !GameExportOptions::ValidConsoleMode(settings.options.developmentConsole))
        return "Choose a valid console mode.";
    if (GameLauncherFile(GameLauncherStem(settings.options)).empty())
        return "Choose a launch file name without .cmd or .exe. Names such as Join are reserved.";
    if (!settings.exportsRoot.is_absolute())
        return "Choose an absolute output folder.";
    return CheckGameIdentity(settings.options.identity);
}

std::string ReadGameExportSettings(const fs::path& projectRoot, const std::string& projectName,
                                   GameExportSettings& settings)
{
    BuildProfilesDocument document;
    if (auto problem = ReadProfiles(projectRoot, document); !problem.empty()) return problem;
    settings.options = std::move(document.gameExport);
    if (settings.options.gameName.empty())
        settings.options.gameName = PathToUtf8(GameExportDirectory({}, projectName));
    settings.profileRevision = std::move(document.contentHash);
    settings.exportsRoot = DefaultGameExportsRoot();
    if (settings.exportsRoot.empty()) settings.exportsRoot = projectRoot / "Build/Export";
    return {};
}

std::string SaveGameExportSettings(const fs::path& projectRoot, GameExportSettings& settings)
{
    if (auto problem = CheckGameExportSettings(settings); !problem.empty()) return problem;
    BuildProfilesDocument document;
    if (auto problem = ReadProfiles(projectRoot, document); !problem.empty()) return problem;
    if (document.contentHash != settings.profileRevision)
        return "Build profiles changed. Reopen Export Game to load the latest settings.";
    auto root = nlohmann::json::parse(document.canonicalJson);
    auto& options = root["gameExport"];
    options["gameName"] = settings.options.gameName;
    options["launcherName"] = settings.options.launcherName;
    options["createZip"] = settings.options.createZip;
    options["packContent"] = settings.options.packContent;
    options["development"]["packContent"] = settings.options.developmentPackContent;
    options["consoleMode"] = settings.options.consoleMode;
    options["mode"] = GameExportModeName(settings.options.mode);
    options["distribution"] = DistributionName(settings.options.distribution);
    auto& server = options["server"];
    server["port"] = settings.options.server.port;
    server["maxPlayers"] = settings.options.server.maxPlayers;
    server["playerRange"] = settings.options.server.playerRange;
    server["openPort"] = settings.options.server.openPort;
    options["development"]["createZip"] = settings.options.developmentZip;
    options["development"]["consoleMode"] = settings.options.developmentConsole;
    auto& identity = options["identity"];
    identity["title"] = settings.options.identity.title;
    identity["version"] = settings.options.identity.version;
    identity["company"] = settings.options.identity.company;
    if (settings.options.identity.iconPng.empty()) identity.erase("iconPng");
    else identity["iconPng"] = settings.options.identity.iconPng;
    const auto canonical = root.dump();
    if (canonical == document.canonicalJson) return {};
    auto bytes = root.dump(2) + "\n";
    if (bytes.size() > 1024 * 1024) bytes = canonical;
    if (bytes.size() > 1024 * 1024) return "The build profiles file would exceed 1 MiB.";
    std::error_code error;
    const auto id = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    if (!AtomicWriteDocument(projectRoot / "BuildProfiles.saga.json", bytes, id, error))
        return "Could not save BuildProfiles.saga.json. Check the project folder permissions.";
    settings.profileRevision = HashDocumentBytes(canonical);
    return {};
}
} // namespace SagaEditor
