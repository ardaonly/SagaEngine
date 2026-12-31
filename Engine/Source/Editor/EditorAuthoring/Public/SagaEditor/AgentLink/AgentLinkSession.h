// SPDX-License-Identifier: MPL-2.0
/// @file AgentLinkSession.h
/// @brief What a coding agent connected to the editor (Claude Code, Codex or
///        any other MCP client) may read and change in the open project.
///
/// The agent speaks the Model Context Protocol (JSON-RPC 2.0). Every tool
/// works on the open project only, through the same documents and undo
/// history the editor's own panels use:
///
/// - It never names a file path. Scenes are named by their id, scripts by a
///   plain file name such as "Door.cs" in the project's script folder.
///   Nothing it sends reaches engine or editor files, or any file outside
///   the project.
/// - Every scene change is an ordinary editor step: it shows at once and
///   Undo takes it back, as if the creator had made it.
/// - A bad call is answered with an error the agent can read; it never
///   leaves a half-made change behind.
/// - In look-only mode the agent can read everything and change nothing.
/// - While the game plays, nothing is changed.

#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace SagaEditor
{

class EditorDocumentWorkspace;
class SelectionManager;
class UndoRedoStack;

/// One line of the Problems list, as an agent reads it.
struct AgentLinkProblem
{
    std::string severity; ///< "error", "warning" or "info".
    std::string source;
    std::string message;
    std::string file;     ///< Project file it is about, when it says.
    std::uint32_t line = 0;
};

/// What the editor around the session lends it. All optional: without a
/// hook the matching tools say they are not available here.
struct AgentLinkHooks
{
    /// Runs an editor command, such as "saga.command.world.play".
    std::function<bool(const std::string& commandId)> runCommand;
    /// True while Play runs or starts.
    std::function<bool()> isPlaying;
    /// The Problems list as it stands.
    std::function<std::vector<AgentLinkProblem>()> problems;
    /// Selects an object of the shown scene, so the creator sees it.
    SelectionManager* selection = nullptr;
};

/// One change an agent made, for the editor to list.
struct AgentLinkChange
{
    std::string tool;    ///< "saga_create_object".
    std::string summary; ///< "Added Coin (coin-2) to Main".
};

class AgentLinkSession
{
public:
    AgentLinkSession(EditorDocumentWorkspace& workspace, UndoRedoStack& journal,
                     AgentLinkHooks hooks = {});
    ~AgentLinkSession();
    AgentLinkSession(const AgentLinkSession&) = delete;
    AgentLinkSession& operator=(const AgentLinkSession&) = delete;

    /// Look-only: the agent reads the project and changes nothing.
    void SetReadOnly(bool readOnly) noexcept;
    [[nodiscard]] bool ReadOnly() const noexcept;

    /// Answers one JSON-RPC message (or a batch of them). Returns the reply
    /// text, or an empty string when the message needs no reply, such as a
    /// notification. Never throws.
    [[nodiscard]] std::string HandleMessage(std::string_view message);

    /// The tools an agent is offered right now, by name.
    [[nodiscard]] std::vector<std::string> ToolNames() const;

    /// The last changes agents made, newest last; at most 200 are kept.
    [[nodiscard]] const std::deque<AgentLinkChange>& Changes() const noexcept;
    /// Called after every change an agent makes.
    void SetOnChange(std::function<void(const AgentLinkChange&)> changed);
    /// The name the last agent gave when it connected, such as "claude-code".
    [[nodiscard]] const std::string& ClientName() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace SagaEditor
