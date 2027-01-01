// SPDX-License-Identifier: MPL-2.0
/// @file CollaborationModelWorkspace.cpp
/// @brief Reading and writing a shared workspace's identity, state and presence
///        report.

#include "SagaCollaboration/CollaborationModel.hpp"
#include "SagaCollaboration/CollaborationModelDetail.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <utility>
namespace SagaCollaboration
{
using namespace CollaborationModelDetail;

namespace
{

[[nodiscard]] Json DiagnosticToJson(
    const SagaShared::Collaboration::CollaborationDiagnostic& diagnostic)
{
    return Json{
        {"severity", ToString(diagnostic.severity)},
        {"code", diagnostic.code},
        {"message", diagnostic.message},
        {"resourceId", diagnostic.resourceId},
    };
}

[[nodiscard]] Json SessionToJson(const LocalWorkspaceSession& session)
{
    return Json{
        {"sessionId", session.sessionId},
        {"workspaceId", session.workspaceId},
        {"projectId", session.projectId},
        {"actor", ActorToJson(session.actor)},
        {"readOnlyMetadataMode", session.readOnlyMetadataMode},
    };
}

[[nodiscard]] CollaborationActor ActorFromJson(const Json& value)
{
    CollaborationActor actor;
    actor.actorId = value.value("actorId", "");
    actor.displayName = value.value("displayName", "");
    actor.rolePlaceholder = value.value("rolePlaceholder", "");
    actor.createdByTool = value.value("createdByTool", "");
    return actor;
}

[[nodiscard]] ArtifactPresence PresenceFromJson(const Json& value)
{
    ArtifactPresence presence;
    presence.actorId = value.value("actorId", "");
    presence.openedProjectId = value.value("openedProjectId", "");
    presence.activeArtifactPath = value.value("activeArtifactPath", "");
    presence.activeBehaviorId = value.value("activeBehaviorId", "");
    presence.viewId = value.value("viewId", "");
    presence.readOnlyMode = value.value("readOnlyMode", true);
    presence.sequence = value.value("sequence", 0ULL);
    return presence;
}

[[nodiscard]] LocalWorkspaceSession SessionFromJson(const Json& value)
{
    LocalWorkspaceSession session;
    session.sessionId = value.value("sessionId", "");
    session.workspaceId = value.value("workspaceId", "");
    session.projectId = value.value("projectId", "");
    if (value.contains("actor") && value["actor"].is_object())
    {
        session.actor = ActorFromJson(value["actor"]);
    }
    session.readOnlyMetadataMode = value.value("readOnlyMetadataMode", true);
    return session;
}

[[nodiscard]] std::optional<std::string> ReadTextFile(const std::filesystem::path& path,
                                                      std::string* diagnostic)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
    {
        if (diagnostic != nullptr)
        {
            *diagnostic = "failed to open input file";
        }
        return std::nullopt;
    }

    std::string content((std::istreambuf_iterator<char>(in)),
                        std::istreambuf_iterator<char>());
    return content;
}

} // namespace

std::string SerializeWorkspaceIdentityJson(const WorkspaceIdentity& identity)
{
    const Json value{
        {"schemaVersion", identity.schemaVersion},
        {"workspaceId", identity.workspaceId},
        {"actorId", identity.actorId},
        {"displayName", identity.displayName},
        {"rolePlaceholder", identity.rolePlaceholder},
        {"createdByTool", identity.createdByTool},
    };
    return value.dump(2) + "\n";
}

std::optional<WorkspaceIdentity> ParseWorkspaceIdentityJson(const std::string& content,
                                                            std::string* diagnostic)
{
    try
    {
        const Json value = Json::parse(content);
        WorkspaceIdentity identity;
        identity.schemaVersion = value.value("schemaVersion", 0U);
        identity.workspaceId = value.value("workspaceId", "");
        identity.actorId = value.value("actorId", "");
        identity.displayName = value.value("displayName", "");
        identity.rolePlaceholder = value.value("rolePlaceholder", "");
        identity.createdByTool = value.value("createdByTool", "");
        if (!IsValid(identity))
        {
            if (diagnostic != nullptr)
            {
                *diagnostic = "invalid workspace identity";
            }
            return std::nullopt;
        }
        return identity;
    }
    catch (const std::exception& ex)
    {
        if (diagnostic != nullptr)
        {
            *diagnostic = ex.what();
        }
        return std::nullopt;
    }
}

bool WriteWorkspaceIdentity(const std::filesystem::path& path,
                            const WorkspaceIdentity& identity,
                            std::string* diagnostic)
{
    if (!IsValid(identity))
    {
        if (diagnostic != nullptr)
        {
            *diagnostic = "invalid workspace identity";
        }
        return false;
    }
    return WriteTextFile(path, SerializeWorkspaceIdentityJson(identity), diagnostic);
}

std::optional<WorkspaceIdentity> ReadWorkspaceIdentity(const std::filesystem::path& path,
                                                       std::string* diagnostic)
{
    const std::optional<std::string> content = ReadTextFile(path, diagnostic);
    if (!content.has_value())
    {
        return std::nullopt;
    }
    return ParseWorkspaceIdentityJson(*content, diagnostic);
}

std::string SerializeWorkspaceStateJson(const CollaborationWorkspaceState& state)
{
    Json actors = Json::array();
    for (const CollaborationActor& actor : state.actors)
    {
        actors.push_back(ActorToJson(actor));
    }

    Json sessions = Json::array();
    for (const LocalWorkspaceSession& session : state.sessions)
    {
        sessions.push_back(SessionToJson(session));
    }

    Json activeArtifactMemory = Json::array();
    for (const ArtifactPresence& presence : state.activeArtifactMemory)
    {
        activeArtifactMemory.push_back(PresenceToJson(presence));
    }

    Json diagnostics = Json::array();
    for (const auto& diagnostic : state.diagnostics)
    {
        diagnostics.push_back(DiagnosticToJson(diagnostic));
    }

    const Json report{
        {"schemaVersion", state.schemaVersion},
        {"tool", state.tool},
        {"command", state.command},
        {"status", state.status},
        {"workspaceId", state.workspaceId},
        {"projectId", state.projectId},
        {"actors", actors},
        {"sessions", sessions},
        {"activeArtifactMemory", activeArtifactMemory},
        {"diagnostics", diagnostics},
    };
    return report.dump(2) + "\n";
}

std::optional<CollaborationWorkspaceState> ParseWorkspaceStateJson(
    const std::string& content,
    std::string* diagnostic)
{
    try
    {
        const Json value = Json::parse(content);
        CollaborationWorkspaceState state;
        state.schemaVersion = value.value("schemaVersion", 0U);
        state.tool = value.value("tool", "");
        state.command = value.value("command", "");
        state.status = value.value("status", "");
        state.workspaceId = value.value("workspaceId", "");
        state.projectId = value.value("projectId", "");

        if (value.contains("actors") && value["actors"].is_array())
        {
            for (const Json& actor : value["actors"])
            {
                state.actors.push_back(ActorFromJson(actor));
            }
        }
        if (value.contains("sessions") && value["sessions"].is_array())
        {
            for (const Json& session : value["sessions"])
            {
                state.sessions.push_back(SessionFromJson(session));
            }
        }
        if (value.contains("activeArtifactMemory") && value["activeArtifactMemory"].is_array())
        {
            for (const Json& presence : value["activeArtifactMemory"])
            {
                state.activeArtifactMemory.push_back(PresenceFromJson(presence));
            }
        }

        if (!IsValid(state))
        {
            if (diagnostic != nullptr)
            {
                *diagnostic = "invalid collaboration workspace state";
            }
            return std::nullopt;
        }
        return state;
    }
    catch (const std::exception& ex)
    {
        if (diagnostic != nullptr)
        {
            *diagnostic = ex.what();
        }
        return std::nullopt;
    }
}

bool WriteWorkspaceState(const std::filesystem::path& path,
                         const CollaborationWorkspaceState& state,
                         std::string* diagnostic)
{
    if (!IsValid(state))
    {
        if (diagnostic != nullptr)
        {
            *diagnostic = "invalid collaboration workspace state";
        }
        return false;
    }
    return WriteTextFile(path, SerializeWorkspaceStateJson(state), diagnostic);
}

std::optional<CollaborationWorkspaceState> ReadWorkspaceState(
    const std::filesystem::path& path,
    std::string* diagnostic)
{
    const std::optional<std::string> content = ReadTextFile(path, diagnostic);
    if (!content.has_value())
    {
        return std::nullopt;
    }
    return ParseWorkspaceStateJson(*content, diagnostic);
}

std::string SerializePresenceReportJson(const std::vector<ArtifactPresence>& presence)
{
    Json entries = Json::array();
    for (const ArtifactPresence& item : presence)
    {
        entries.push_back(PresenceToJson(item));
    }

    const Json report{
        {"schemaVersion", 0},
        {"ephemeral", true},
        {"presence", entries},
    };
    return report.dump(2) + "\n";
}

bool WritePresenceReport(const std::filesystem::path& path,
                         const std::vector<ArtifactPresence>& presence,
                         std::string* diagnostic)
{
    return WriteTextFile(path, SerializePresenceReportJson(presence), diagnostic);
}

} // namespace SagaCollaboration
