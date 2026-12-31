// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/AgentLink/AgentLinkHttp.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <random>
#include <string>

namespace SagaEditor
{
namespace
{
constexpr std::size_t kMaxHeaderBytes = 32 * 1024;

std::string Lower(std::string_view text)
{
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

std::string_view Trim(std::string_view text)
{
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r')) text.remove_suffix(1);
    return text;
}

const char* Reason(int status)
{
    switch (status)
    {
    case 200: return "OK";
    case 202: return "Accepted";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 411: return "Length Required";
    case 413: return "Payload Too Large";
    case 415: return "Unsupported Media Type";
    default: return "Error";
    }
}

std::string Response(int status, std::string_view contentType, std::string_view body,
                     std::string_view extraHeaders = {})
{
    std::string out = "HTTP/1.1 " + std::to_string(status) + " " + Reason(status) + "\r\n";
    if (!contentType.empty()) out += "Content-Type: " + std::string(contentType) + "\r\n";
    out += "Content-Length: " + std::to_string(body.size()) + "\r\n";
    out += "Cache-Control: no-store\r\n";
    out += "Connection: close\r\n";
    out += extraHeaders;
    out += "\r\n";
    out += body;
    return out;
}

/// The host part of "127.0.0.1:47615", "[::1]:47615" or "http://localhost:47615".
std::string HostOf(std::string_view value)
{
    if (const auto scheme = value.find("://"); scheme != std::string_view::npos)
        value.remove_prefix(scheme + 3);
    if (const auto slash = value.find('/'); slash != std::string_view::npos) value = value.substr(0, slash);
    if (!value.empty() && value.front() == '[')
    {
        const auto close = value.find(']');
        return Lower(close == std::string_view::npos ? value : value.substr(0, close + 1));
    }
    if (const auto colon = value.find(':'); colon != std::string_view::npos) value = value.substr(0, colon);
    return Lower(value);
}

bool IsLoopbackHost(std::string_view host)
{
    return host == "127.0.0.1" || host == "localhost" || host == "[::1]";
}

/// Compares without stopping at the first difference, so timing tells nothing.
bool SameSecret(std::string_view a, std::string_view b)
{
    unsigned char difference = a.size() == b.size() ? 0 : 1;
    const auto n = std::max(a.size(), b.size());
    for (std::size_t i = 0; i < n; ++i)
    {
        const auto x = i < a.size() ? static_cast<unsigned char>(a[i]) : 0;
        const auto y = i < b.size() ? static_cast<unsigned char>(b[i]) : 0;
        difference |= static_cast<unsigned char>(x ^ y);
    }
    return difference == 0;
}

std::string Header(const AgentLinkHttpRequest& request, const char* name)
{
    const auto it = request.headers.find(name);
    return it == request.headers.end() ? std::string{} : it->second;
}

std::string JsonMessage(std::string_view text)
{
    std::string escaped;
    for (char c : text)
    {
        if (c == '"' || c == '\\') { escaped += '\\'; escaped += c; }
        else if (static_cast<unsigned char>(c) < 0x20) escaped += ' ';
        else escaped += c;
    }
    return R"({"error":")" + escaped + "\"}";
}
} // namespace

AgentLinkHttpParse ParseAgentLinkHttpRequest(std::string_view received)
{
    AgentLinkHttpParse parse;
    const auto end = received.find("\r\n\r\n");
    if (end == std::string_view::npos)
    {
        parse.state = received.size() > kMaxHeaderBytes ? AgentLinkHttpState::Bad : AgentLinkHttpState::Incomplete;
        return parse;
    }
    if (end > kMaxHeaderBytes) { parse.state = AgentLinkHttpState::Bad; return parse; }
    const auto head = received.substr(0, end);
    const auto lineEnd = head.find("\r\n");
    const auto requestLine = head.substr(0, lineEnd);
    const auto firstSpace = requestLine.find(' ');
    const auto secondSpace = firstSpace == std::string_view::npos ? std::string_view::npos
                                                                  : requestLine.find(' ', firstSpace + 1);
    if (firstSpace == std::string_view::npos || secondSpace == std::string_view::npos ||
        requestLine.substr(secondSpace + 1).rfind("HTTP/1.", 0) != 0)
    {
        parse.state = AgentLinkHttpState::Bad;
        return parse;
    }
    auto& request = parse.request;
    request.method = std::string(requestLine.substr(0, firstSpace));
    auto target = requestLine.substr(firstSpace + 1, secondSpace - firstSpace - 1);
    if (const auto query = target.find('?'); query != std::string_view::npos) target = target.substr(0, query);
    request.path = std::string(target);

    std::size_t cursor = lineEnd == std::string_view::npos ? head.size() : lineEnd + 2;
    while (cursor < head.size())
    {
        auto next = head.find("\r\n", cursor);
        if (next == std::string_view::npos) next = head.size();
        const auto line = head.substr(cursor, next - cursor);
        cursor = next + 2;
        const auto colon = line.find(':');
        if (colon == std::string_view::npos || colon == 0) { parse.state = AgentLinkHttpState::Bad; return parse; }
        auto name = Lower(Trim(line.substr(0, colon)));
        auto value = std::string(Trim(line.substr(colon + 1)));
        auto [it, added] = request.headers.emplace(std::move(name), value);
        if (!added) it->second += ", " + value;
    }

    if (request.headers.count("transfer-encoding"))
    {
        // Agents send a length; a chunked body is not read here.
        parse.state = AgentLinkHttpState::Bad;
        return parse;
    }
    std::size_t length = 0;
    if (const auto it = request.headers.find("content-length"); it != request.headers.end())
    {
        const auto& text = it->second;
        const auto result = std::from_chars(text.data(), text.data() + text.size(), length);
        if (result.ec != std::errc{} || result.ptr != text.data() + text.size())
        {
            parse.state = AgentLinkHttpState::Bad;
            return parse;
        }
    }
    if (length > kAgentLinkMaxBody) { parse.state = AgentLinkHttpState::TooLarge; return parse; }
    const auto bodyStart = end + 4;
    if (received.size() - bodyStart < length) return parse; // Incomplete.
    request.body = std::string(received.substr(bodyStart, length));
    parse.consumed = bodyStart + length;
    parse.state = AgentLinkHttpState::Complete;
    return parse;
}

std::string AgentLinkHttpStatus(int status, std::string_view text)
{
    return Response(status, "application/json", JsonMessage(text));
}

std::string AnswerAgentLinkHttp(const AgentLinkHttpRequest& request, std::string_view token,
                                const std::function<std::string(std::string_view)>& handle)
{
    // A web page the creator has open must not reach the editor: browsers
    // say where a request comes from, agents do not.
    const auto origin = Header(request, "origin");
    if (!origin.empty() && origin != "null" && !IsLoopbackHost(HostOf(origin)))
        return AgentLinkHttpStatus(403, "Requests from web pages are refused.");
    if (const auto host = Header(request, "host"); !host.empty() && !IsLoopbackHost(HostOf(host)))
        return AgentLinkHttpStatus(403, "Only this computer can use the Saga connection.");
    if (request.path != "/mcp" && request.path != "/mcp/")
        return AgentLinkHttpStatus(404, "The Saga connection is at /mcp.");
    if (request.method != "POST")
        // No server-sent events: everything is answered in the reply.
        return Response(405, "application/json", JsonMessage("Send MCP messages with POST."), "Allow: POST\r\n");

    const auto authorization = Header(request, "authorization");
    constexpr std::string_view kBearer = "bearer ";
    const bool bearer = authorization.size() > kBearer.size() &&
                        Lower(std::string_view(authorization).substr(0, kBearer.size())) == kBearer;
    if (token.empty() || !bearer ||
        !SameSecret(Trim(std::string_view(authorization).substr(kBearer.size())), token))
        return AgentLinkHttpStatus(401, "The Saga connection needs its token. Copy the setup again from "
                                        "AI Connection in the editor's View menu.");

    const auto contentType = Lower(Header(request, "content-type"));
    if (contentType.find("application/json") == std::string::npos)
        return AgentLinkHttpStatus(415, "Send MCP messages as application/json.");
    if (!request.headers.count("content-length"))
        return AgentLinkHttpStatus(411, "Send the body's length.");

    const auto reply = handle(request.body);
    if (reply.empty()) return Response(202, {}, {});
    return Response(200, "application/json", reply);
}

std::string MakeAgentLinkToken()
{
    std::random_device device;
    std::uniform_int_distribution<int> digit(0, 15);
    constexpr std::array<char, 16> kHex{'0', '1', '2', '3', '4', '5', '6', '7',
                                        '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'};
    std::string token;
    for (int i = 0; i < 32; ++i) token += kHex[static_cast<std::size_t>(digit(device))];
    return token;
}

std::string ClaudeCodeAgentLinkCommand(std::uint16_t port, std::string_view token)
{
    return "claude mcp add --transport http --scope user saga http://127.0.0.1:" + std::to_string(port) +
           "/mcp --header \"Authorization: Bearer " + std::string(token) + "\"";
}

std::string CodexAgentLinkConfig(std::uint16_t port, std::string_view token)
{
    return "[mcp_servers.saga]\n"
           "url = \"http://127.0.0.1:" + std::to_string(port) + "/mcp\"\n"
           "http_headers = { \"Authorization\" = \"Bearer " + std::string(token) + "\" }\n";
}

} // namespace SagaEditor
