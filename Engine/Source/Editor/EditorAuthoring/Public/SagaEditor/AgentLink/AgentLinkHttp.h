// SPDX-License-Identifier: MPL-2.0
/// @file AgentLinkHttp.h
/// @brief The HTTP side of the editor's agent connection: reads a request a
///        coding agent sent to http://127.0.0.1:<port>/mcp and writes the
///        answer. The socket itself belongs to the editor window.
///
/// Only a request that carries the connection's token, comes from this
/// computer's own address and posts JSON to /mcp reaches the session; a web
/// page in a browser can not use the connection, because its Origin is
/// refused.

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>

namespace SagaEditor
{

/// The port the connection listens on unless the creator picks another.
inline constexpr std::uint16_t kAgentLinkDefaultPort = 47615;
/// The largest request body read.
inline constexpr std::size_t kAgentLinkMaxBody = 4 * 1024 * 1024;

struct AgentLinkHttpRequest
{
    std::string method;                         ///< "POST".
    std::string path;                           ///< "/mcp", without a query.
    std::map<std::string, std::string> headers; ///< Names in lower case.
    std::string body;
};

enum class AgentLinkHttpState
{
    Incomplete, ///< More bytes are needed.
    Complete,   ///< `request` is whole; `consumed` bytes were used.
    Bad,        ///< Not HTTP this side understands; answer 400 and close.
    TooLarge,   ///< Over kAgentLinkMaxBody; answer 413 and close.
};

struct AgentLinkHttpParse
{
    AgentLinkHttpState state = AgentLinkHttpState::Incomplete;
    AgentLinkHttpRequest request;
    std::size_t consumed = 0;
};

/// Reads one request from the bytes received so far.
[[nodiscard]] AgentLinkHttpParse ParseAgentLinkHttpRequest(std::string_view received);

/// The whole HTTP response for a request. `handle` gets the JSON body and
/// returns the JSON reply, or an empty string when there is none (202).
[[nodiscard]] std::string AnswerAgentLinkHttp(const AgentLinkHttpRequest& request,
                                              std::string_view token,
                                              const std::function<std::string(std::string_view)>& handle);

/// A plain response for a request that could not be read.
[[nodiscard]] std::string AgentLinkHttpStatus(int status, std::string_view text);

/// A new secret for the connection: 32 random hex digits.
[[nodiscard]] std::string MakeAgentLinkToken();

/// What the creator pastes in a terminal to add Saga to Claude Code.
[[nodiscard]] std::string ClaudeCodeAgentLinkCommand(std::uint16_t port, std::string_view token);
/// What the creator adds to ~/.codex/config.toml to add Saga to Codex.
[[nodiscard]] std::string CodexAgentLinkConfig(std::uint16_t port, std::string_view token);

} // namespace SagaEditor
