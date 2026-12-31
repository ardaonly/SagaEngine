// SPDX-License-Identifier: MPL-2.0
/// @file AgentLink.h
/// @brief AI Connection: lets a coding agent on this computer, such as
///        Claude Code or Codex, work in the open project over MCP.
///
/// Off until the creator turns it on in the AI Connection window (View
/// menu). It listens on 127.0.0.1 only and needs its token. What an agent
/// may do is in SagaEditor/AgentLink/AgentLinkSession.h: it changes the open
/// project through the editor's own undo history and never touches engine
/// or editor files.

#pragma once

#include <functional>
#include <memory>
#include <string>

class QWidget;

namespace SagaEditor
{

class EditorHost;

class AgentLinkController final
{
public:
    /// `notify` gets a short line for the status bar when an agent changes
    /// something. `parent` owns the window.
    AgentLinkController(EditorHost& host, QWidget* parent,
                        std::function<void(const std::string&)> notify = {});
    ~AgentLinkController();
    AgentLinkController(const AgentLinkController&) = delete;
    AgentLinkController& operator=(const AgentLinkController&) = delete;

    /// Listens again when the creator left the connection on last time.
    void Start();
    /// Opens the AI Connection window.
    void ShowWindow();
    [[nodiscard]] bool Listening() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace SagaEditor
