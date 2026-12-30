// SPDX-License-Identifier: MPL-2.0

#include "RuntimeLaunchSession.h"

#include <SagaRuntime/Play/ExportRunPaths.hpp>
#include <nlohmann/json.hpp>

#include <fstream>
#include <set>
#include <sstream>

namespace SagaRuntimeApp
{
namespace
{
using Json = nlohmann::json;
namespace Play = SagaRuntime::Play;

std::filesystem::path FindBuildRoot(std::filesystem::path path)
{
    path = path.lexically_normal();
    for (auto cursor = path; !cursor.empty(); cursor = cursor.parent_path())
    {
        if (cursor.filename() == "Build") return cursor;
        if (cursor == cursor.root_path()) break;
    }
    return {};
}

bool Exact(const Json& value, std::initializer_list<std::string_view> fields)
{
    if (!value.is_object()) return false;
    const std::set<std::string_view> allowed(fields);
    for (auto item = value.cbegin(); item != value.cend(); ++item)
        if (!allowed.contains(item.key())) return false;
    return true;
}
}

std::string RuntimeLaunchSession::ReadFile(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    std::ostringstream bytes;
    if (input) bytes << input.rdbuf();
    return bytes.str();
}

bool RuntimeLaunchSession::WriteJson(const std::filesystem::path& path, const Json& value)
{
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    if (error) return false;
    auto temporary = path;
    temporary += ".tmp";
    {
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        const auto bytes = value.dump(2) + "\n";
        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        if (!output) return false;
    }
    std::filesystem::rename(temporary, path, error);
    return !error;
}

bool RuntimeLaunchSession::ConfigureExportRun(
    Play::ResolvedLocalLaunchEnvelope& envelope, const std::string& exportRunId)
{
    if (exportRunId.empty()) return true;
    const auto paths = Play::ExportRunPaths::ForId(exportRunId);
    if (!paths || !paths->CanStart()) return false;
    envelope.resultPath = paths->result;
    envelope.startupReadyPath = paths->ready;
    envelope.logPath = paths->log;
    envelope.stopPath = paths->stop;
    return true;
}

RuntimeLaunchReadResult RuntimeLaunchSession::ReadEnvelope(
    const std::filesystem::path& path, const std::string& outputTag)
{
    RuntimeLaunchReadResult result;
    Json root;
    try { root = Json::parse(ReadFile(path)); }
    catch (const Json::exception& error)
    {
        result.diagnostics.push_back({"Runtime.Envelope.JsonInvalid", error.what(), path.string()});
        return result;
    }
    if (!Exact(root, {"artifacts", "canonicalManifestHash", "canonicalManifestPath",
                      "environment", "logPath", "playSessionId", "resultPath",
                      "runtimeExecutable", "schemaVersion", "startupReadyPath",
                      "stopPath", "workingDirectory", "contentIndexHash"}) ||
        root.value("schemaVersion", -1) != 1 || !root.contains("artifacts") ||
        !root["artifacts"].is_object() || !root.contains("environment") ||
        !root["environment"].is_object())
    {
        result.diagnostics.push_back({"Runtime.Envelope.SchemaInvalid",
            "Local launch envelope schema version 1 is required.", path.string()});
        return result;
    }
    auto& envelope = result.envelope;
    // An exported game records its paths relative to this envelope so the
    // folder can be moved or copied to another machine.
    const auto envelopeDirectory = std::filesystem::absolute(path).parent_path();
    const auto local = [&](const std::string& text) -> std::filesystem::path
    {
        const std::filesystem::path value(text);
        if (value.empty() || value.is_absolute()) return value;
        return (envelopeDirectory / value).lexically_normal();
    };
    envelope.schemaVersion = 1;
    envelope.playSessionId = root.value("playSessionId", std::string{});
    envelope.canonicalManifestPath = local(root.value("canonicalManifestPath", std::string{}));
    envelope.canonicalManifestHash = root.value("canonicalManifestHash", std::string{});
    envelope.runtimeExecutable = local(root.value("runtimeExecutable", std::string{}));
    envelope.workingDirectory = local(root.value("workingDirectory", std::string{}));
    envelope.resultPath = local(root.value("resultPath", std::string{}));
    envelope.logPath = local(root.value("logPath", std::string{}));
    envelope.stopPath = local(root.value("stopPath", std::string{}));
    envelope.startupReadyPath = local(root.value("startupReadyPath", std::string{}));
    for (const auto& [id, value] : root["artifacts"].items())
        if (value.is_string() && !id.empty()) envelope.artifacts.emplace(id, local(value.get<std::string>()));
        else result.diagnostics.push_back({"Runtime.Envelope.ArtifactInvalid",
            "Artifact entries require non-empty logical ids and paths.", id});
    for (const auto& [name, value] : root["environment"].items())
        if (value.is_string() && !name.empty()) envelope.environment.emplace(name, value.get<std::string>());
        else result.diagnostics.push_back({"Runtime.Envelope.EnvironmentInvalid",
            "Environment entries require string names and values.", name});
    const auto buildRoot = FindBuildRoot(envelope.workingDirectory);
    auto validation = Play::ValidateLocalEnvelope(envelope,
        {buildRoot, buildRoot.parent_path(), envelope.runtimeExecutable.parent_path()});
    result.diagnostics.insert(result.diagnostics.end(), validation.begin(), validation.end());
    if (result.diagnostics.empty() && root.contains("contentIndexHash"))
    {
        const auto& hash = root.at("contentIndexHash");
        if (!buildRoot.empty() && hash.is_string())
            envelope.contentPack = Play::ContentPack::Open(buildRoot.parent_path() / "Content.pak",
                envelope.workingDirectory / "Content/objects", hash.get_ref<const std::string&>());
        if (!envelope.contentPack)
            result.diagnostics.push_back({"Runtime.Content.IndexInvalid",
                "The game content pack is missing or its index is damaged.", "Content.pak"});
    }
    if (!outputTag.empty())
        for (auto* output : {&envelope.resultPath, &envelope.startupReadyPath, &envelope.logPath})
            if (!output->empty())
                output->replace_filename(output->stem().string() + "." + outputTag +
                                         output->extension().string());
    return result;
}

bool RuntimeLaunchSession::VerifyFile(
    const std::map<std::string, std::filesystem::path>& paths,
    const Play::ArtifactIdentity& identity,
    std::vector<Play::RuntimeDiagnostic>& diagnostics)
{
    const auto item = paths.find(identity.logicalId);
    if (item == paths.end() || Play::Sha256Bytes(ReadFile(item->second)) != identity.hash)
    {
        diagnostics.push_back({"Runtime.Launch.ArtifactHashMismatch",
            "Resolved artifact bytes do not match the canonical launch identity.", identity.logicalId});
        return false;
    }
    return true;
}

std::optional<RuntimePlayError> RuntimeLaunchSession::PublishReady(
    const Play::ResolvedLocalLaunchEnvelope& envelope)
{
    if (!WriteJson(envelope.startupReadyPath,
            {{"canonicalLaunchManifestHash", envelope.canonicalManifestHash},
             {"playSessionId", envelope.playSessionId}, {"schemaVersion", 1},
             {"status", "Ready"}}))
        return RuntimePlayError{"Runtime.Startup.ReadyPublishFailed",
            "The session-bound startup-ready record could not be published.",
            "LaunchValidationFailure"};
    return std::nullopt;
}

} // namespace SagaRuntimeApp
