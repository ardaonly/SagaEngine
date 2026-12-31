// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/AgentLink/AgentLinkHttp.h"

#include <gtest/gtest.h>

#include <string>

namespace
{
using namespace SagaEditor;

constexpr const char* kToken = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";

std::string Post(const std::string& body, const std::string& extraHeaders = {})
{
    return "POST /mcp HTTP/1.1\r\nHost: 127.0.0.1:47615\r\nContent-Type: application/json\r\n"
           "Authorization: Bearer " + std::string(kToken) + "\r\n" + extraHeaders +
           "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
}

AgentLinkHttpRequest Parsed(const std::string& bytes)
{
    const auto parse = ParseAgentLinkHttpRequest(bytes);
    EXPECT_EQ(parse.state, AgentLinkHttpState::Complete);
    return parse.request;
}

std::string Answer(const AgentLinkHttpRequest& request, std::string_view token = kToken)
{
    return AnswerAgentLinkHttp(request, token, [](std::string_view body) { return std::string(body); });
}

bool HasStatus(const std::string& response, int status)
{
    return response.rfind("HTTP/1.1 " + std::to_string(status) + " ", 0) == 0;
}
} // namespace

TEST(AgentLinkHttpTests, ReadsARequestOnlyOnceItIsWhole)
{
    const std::string body = R"({"jsonrpc":"2.0","id":1,"method":"ping"})";
    const auto bytes = Post(body);
    EXPECT_EQ(ParseAgentLinkHttpRequest(bytes.substr(0, 20)).state, AgentLinkHttpState::Incomplete);
    EXPECT_EQ(ParseAgentLinkHttpRequest(bytes.substr(0, bytes.size() - 1)).state,
              AgentLinkHttpState::Incomplete);
    const auto parse = ParseAgentLinkHttpRequest(bytes + bytes);
    ASSERT_EQ(parse.state, AgentLinkHttpState::Complete);
    EXPECT_EQ(parse.consumed, bytes.size());
    EXPECT_EQ(parse.request.method, "POST");
    EXPECT_EQ(parse.request.path, "/mcp");
    EXPECT_EQ(parse.request.body, body);
    EXPECT_EQ(parse.request.headers.at("content-type"), "application/json");
}

TEST(AgentLinkHttpTests, RefusesWhatItCanNotRead)
{
    EXPECT_EQ(ParseAgentLinkHttpRequest("not http\r\n\r\n").state, AgentLinkHttpState::Bad);
    EXPECT_EQ(ParseAgentLinkHttpRequest("POST /mcp HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n").state,
              AgentLinkHttpState::Bad);
    EXPECT_EQ(ParseAgentLinkHttpRequest("POST /mcp HTTP/1.1\r\nContent-Length: abc\r\n\r\n").state,
              AgentLinkHttpState::Bad);
    EXPECT_EQ(ParseAgentLinkHttpRequest("POST /mcp HTTP/1.1\r\nContent-Length: 999999999\r\n\r\n").state,
              AgentLinkHttpState::TooLarge);
    EXPECT_EQ(ParseAgentLinkHttpRequest(std::string(64 * 1024, 'a')).state, AgentLinkHttpState::Bad);
}

TEST(AgentLinkHttpTests, AnswersOnlyTheTokenFromThisComputer)
{
    const auto request = Parsed(Post(R"({"x":1})"));
    const auto ok = Answer(request);
    EXPECT_TRUE(HasStatus(ok, 200)) << ok;
    EXPECT_NE(ok.find("\r\n\r\n{\"x\":1}"), std::string::npos);

    EXPECT_TRUE(HasStatus(Answer(request, "another-token"), 401));
    EXPECT_TRUE(HasStatus(Answer(request, ""), 401)) << "an empty token opens nothing";

    auto noToken = request;
    noToken.headers.erase("authorization");
    EXPECT_TRUE(HasStatus(Answer(noToken), 401));

    auto webPage = request;
    webPage.headers["origin"] = "https://example.com";
    EXPECT_TRUE(HasStatus(Answer(webPage), 403)) << "a web page in a browser can not use the connection";

    auto localPage = request;
    localPage.headers["origin"] = "http://localhost:5173";
    EXPECT_TRUE(HasStatus(Answer(localPage), 200));

    auto rebound = request;
    rebound.headers["host"] = "attacker.example:47615";
    EXPECT_TRUE(HasStatus(Answer(rebound), 403));
}

TEST(AgentLinkHttpTests, SpeaksOnlyMcpOverPost)
{
    const auto request = Parsed(Post("{}"));
    auto get = request;
    get.method = "GET";
    const auto refused = Answer(get);
    EXPECT_TRUE(HasStatus(refused, 405));
    EXPECT_NE(refused.find("Allow: POST"), std::string::npos);

    auto elsewhere = request;
    elsewhere.path = "/files";
    EXPECT_TRUE(HasStatus(Answer(elsewhere), 404));

    auto text = request;
    text.headers["content-type"] = "text/plain";
    EXPECT_TRUE(HasStatus(Answer(text), 415));

    const auto notification = AnswerAgentLinkHttp(request, kToken, [](std::string_view) { return std::string(); });
    EXPECT_TRUE(HasStatus(notification, 202));
}

TEST(AgentLinkHttpTests, SetupLinesCarryThePortAndToken)
{
    const auto token = MakeAgentLinkToken();
    EXPECT_EQ(token.size(), 32u);
    EXPECT_NE(token, MakeAgentLinkToken());
    const auto claude = ClaudeCodeAgentLinkCommand(47615, token);
    EXPECT_NE(claude.find("claude mcp add --transport http"), std::string::npos);
    EXPECT_NE(claude.find("http://127.0.0.1:47615/mcp"), std::string::npos);
    EXPECT_NE(claude.find("Bearer " + token), std::string::npos);
    const auto codex = CodexAgentLinkConfig(50000, token);
    EXPECT_NE(codex.find("[mcp_servers.saga]"), std::string::npos);
    EXPECT_NE(codex.find("url = \"http://127.0.0.1:50000/mcp\""), std::string::npos);
    EXPECT_NE(codex.find("Bearer " + token), std::string::npos);
}
