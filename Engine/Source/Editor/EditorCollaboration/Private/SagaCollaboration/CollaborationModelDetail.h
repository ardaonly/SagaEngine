// SPDX-License-Identifier: MPL-2.0
/// @file CollaborationModelDetail.h
/// @brief The JSON converters and file helpers the CollaborationModel*.cpp
///        files share. Private to them.

#pragma once

#include "SagaCollaboration/CollaborationModel.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <fstream>
#include <utility>

namespace SagaCollaboration::CollaborationModelDetail
{

using Json = nlohmann::ordered_json;

[[nodiscard]] inline Json ActorToJson(const CollaborationActor& actor)
{
    return Json{
        {"actorId", actor.actorId},
        {"displayName", actor.displayName},
        {"rolePlaceholder", actor.rolePlaceholder},
        {"createdByTool", actor.createdByTool},
    };
}

[[nodiscard]] inline Json PresenceToJson(const ArtifactPresence& presence)
{
    return Json{
        {"actorId", presence.actorId},
        {"openedProjectId", presence.openedProjectId},
        {"activeArtifactKind", ToString(presence.activeArtifactKind)},
        {"activeArtifactPath", presence.activeArtifactPath},
        {"activeBehaviorId", presence.activeBehaviorId},
        {"viewId", presence.viewId},
        {"readOnlyMode", presence.readOnlyMode},
        {"sequence", presence.sequence},
    };
}

[[nodiscard]] inline const char* ToString(
    SagaShared::Collaboration::CollaborationDiagnosticSeverity severity) noexcept
{
    using Severity = SagaShared::Collaboration::CollaborationDiagnosticSeverity;
    switch (severity)
    {
    case Severity::Info:
        return "Info";
    case Severity::Warning:
        return "Warning";
    case Severity::Error:
        return "Error";
    }
    return "Info";
}

[[nodiscard]] inline bool WriteTextFile(const std::filesystem::path& path,
                                        const std::string& content,
                                        std::string* diagnostic)
{
    std::error_code ec;
    const std::filesystem::path parent = path.parent_path();
    if (!parent.empty())
    {
        std::filesystem::create_directories(parent, ec);
        if (ec)
        {
            if (diagnostic != nullptr)
            {
                *diagnostic = ec.message();
            }
            return false;
        }
    }

    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
    {
        if (diagnostic != nullptr)
        {
            *diagnostic = "failed to open output file";
        }
        return false;
    }

    out << content;
    return static_cast<bool>(out);
}

} // namespace SagaCollaboration::CollaborationModelDetail
