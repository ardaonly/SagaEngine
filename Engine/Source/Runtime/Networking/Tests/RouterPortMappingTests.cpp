// SPDX-License-Identifier: MPL-2.0

#include "SagaEngine/Networking/RouterPortMapping.h"

#include <gtest/gtest.h>

#include <array>
#include <asio.hpp>
#include <cstdio>
#include <functional>
#include <map>
#include <mutex>
#include <thread>

namespace SagaEngine::Networking
{
namespace
{

using namespace RouterPortMappingDetail;

// ─── Pieces ──────────────────────────────────────────────────────────────────

TEST(RouterPortMappingTests, ParsesAndResolvesUrls)
{
    const auto url = ParseHttpUrl("http://192.168.1.1:5000/rootDesc.xml");
    ASSERT_TRUE(url.has_value());
    EXPECT_EQ(url->host, "192.168.1.1");
    EXPECT_EQ(url->port, 5000);
    EXPECT_EQ(url->path, "/rootDesc.xml");
    EXPECT_EQ(ParseHttpUrl("http://192.168.1.1")->path, "/");
    EXPECT_FALSE(ParseHttpUrl("https://192.168.1.1/"));
    EXPECT_FALSE(ParseHttpUrl("http://user@192.168.1.1/"));
    EXPECT_FALSE(ParseHttpUrl("http://192.168.1.1:99999/"));

    EXPECT_EQ(ResolveUrl("http://192.168.1.1:5000/igd/desc.xml", "/ctl/IPConn"),
              "http://192.168.1.1:5000/ctl/IPConn");
    EXPECT_EQ(ResolveUrl("http://192.168.1.1:5000/igd/desc.xml", "ctl"),
              "http://192.168.1.1:5000/igd/ctl");
    EXPECT_EQ(ResolveUrl("http://192.168.1.1:5000/", "http://192.168.1.1:6000/x"),
              "http://192.168.1.1:6000/x");
}

TEST(RouterPortMappingTests, ReadsTheLocationOfAnSsdpAnswer)
{
    EXPECT_EQ(SsdpLocation("HTTP/1.1 200 OK\r\nCACHE-CONTROL: max-age=120\r\n"
                           "Location:  http://192.168.1.1:1900/igd.xml \r\nST: x\r\n\r\n"),
              "http://192.168.1.1:1900/igd.xml");
    EXPECT_EQ(SsdpLocation("HTTP/1.1 200 OK\r\n\r\n"), "");
}

TEST(RouterPortMappingTests, FindsWanServicesIpFirst)
{
    const std::string xml =
        "<root><URLBase>http://192.168.1.1:49152/</URLBase><device><serviceList>"
        "<service><serviceType>urn:schemas-upnp-org:service:Layer3Forwarding:1</serviceType>"
        "<controlURL>/l3f</controlURL></service>"
        "<service><serviceType>urn:schemas-upnp-org:service:WANPPPConnection:1</serviceType>"
        "<controlURL>/ppp</controlURL></service>"
        "<service><serviceType>urn:schemas-upnp-org:service:WANIPConnection:2</serviceType>"
        "<controlURL>ip</controlURL></service>"
        "</serviceList></device></root>";
    const auto services = FindWanServices(xml, "http://192.168.1.1:5000/desc.xml");
    ASSERT_EQ(services.size(), 2u);
    EXPECT_EQ(services[0].serviceType, "urn:schemas-upnp-org:service:WANIPConnection:2");
    EXPECT_EQ(services[0].controlUrl, "http://192.168.1.1:49152/ip");
    EXPECT_EQ(services[1].controlUrl, "http://192.168.1.1:49152/ppp");
}

TEST(RouterPortMappingTests, ReadsXmlValuesWithAndWithoutPrefixes)
{
    EXPECT_EQ(XmlValue("<s:Body><u:R><NewExternalIPAddress>85.1.2.3</NewExternalIPAddress></u:R>",
                       "NewExternalIPAddress"),
              "85.1.2.3");
    EXPECT_EQ(XmlValue("<e:errorCode> 718 </e:errorCode>", "errorCode"), "718");
    // A tag that only ends with the name is not the name.
    EXPECT_EQ(XmlValue("<NewExternalPort>27015</NewExternalPort>", "Port"), "");
}

TEST(RouterPortMappingTests, DecodesChunkedBodies)
{
    int status = 0;
    const auto body = HttpBody("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
                               "5\r\nhello\r\n6\r\n world\r\n0\r\n\r\n",
                               status);
    ASSERT_TRUE(body.has_value());
    EXPECT_EQ(status, 200);
    EXPECT_EQ(*body, "hello world");

    EXPECT_EQ(*HttpBody("HTTP/1.1 500 Internal Server Error\r\nContent-Length: 2\r\n\r\nno",
                        status),
              "no");
    EXPECT_EQ(status, 500);
}

TEST(RouterPortMappingTests, KnowsWhichAddressesTheInternetCannotReach)
{
    EXPECT_TRUE(IsUnreachableIpv4("192.168.1.20"));
    EXPECT_TRUE(IsUnreachableIpv4("10.0.0.1"));
    EXPECT_TRUE(IsUnreachableIpv4("172.20.0.1"));
    EXPECT_TRUE(IsUnreachableIpv4("100.72.10.5")); // Shared carrier network.
    EXPECT_TRUE(IsUnreachableIpv4("garbage"));
    EXPECT_FALSE(IsUnreachableIpv4("85.104.12.7"));
    EXPECT_FALSE(IsUnreachableIpv4("172.32.0.1"));
}

// ─── A router on the loopback address ────────────────────────────────────────

class FakeRouter
{
public:
    FakeRouter()
        : acceptor_(io_, asio::ip::tcp::endpoint(asio::ip::make_address_v4("127.0.0.1"), 0))
    {
        Accept();
        thread_ = std::thread([this] { io_.run(); });
    }
    ~FakeRouter()
    {
        io_.stop();
        thread_.join();
    }

    [[nodiscard]] std::string DescriptionUrl() const
    {
        return "http://127.0.0.1:" + std::to_string(acceptor_.local_endpoint().port()) +
               "/rootDesc.xml";
    }

    /// Action name to the HTTP status and body it answers with.
    void Answer(const std::string& action, int status, std::string body)
    {
        std::lock_guard lock(mutex_);
        answers_[action] = {status, std::move(body)};
    }
    [[nodiscard]] std::vector<std::string> Calls()
    {
        std::lock_guard lock(mutex_);
        return calls_;
    }
    [[nodiscard]] std::vector<std::string> Bodies()
    {
        std::lock_guard lock(mutex_);
        return bodies_;
    }

private:
    struct Connection
    {
        explicit Connection(asio::io_context& io) : socket(io) {}
        asio::ip::tcp::socket socket;
        std::string data;
        std::array<char, 4096> buffer{};
        std::string reply;
    };

    void Accept()
    {
        auto connection = std::make_shared<Connection>(io_);
        acceptor_.async_accept(connection->socket,
                               [this, connection](const asio::error_code& error) {
                                   if (!error)
                                       Read(connection);
                                   Accept();
                               });
    }

    void Read(const std::shared_ptr<Connection>& connection)
    {
        connection->socket.async_read_some(
            asio::buffer(connection->buffer),
            [this, connection](const asio::error_code& error, std::size_t size) {
                if (error)
                    return;
                connection->data.append(connection->buffer.data(), size);
                const auto end = connection->data.find("\r\n\r\n");
                if (end == std::string::npos)
                    return Read(connection);
                std::size_t length = 0;
                const auto header = connection->data.find("Content-Length: ");
                if (header != std::string::npos && header < end)
                    length = std::stoul(connection->data.substr(header + 16));
                if (connection->data.size() < end + 4 + length)
                    return Read(connection);
                Respond(connection);
            });
    }

    void Respond(const std::shared_ptr<Connection>& connection)
    {
        int status = 200;
        std::string body;
        bool chunked = false;
        if (connection->data.rfind("GET /rootDesc.xml", 0) == 0)
        {
            chunked = true; // Many routers send their description chunked.
            body =
                "<?xml version=\"1.0\"?><root><device><deviceList><device><serviceList><service>"
                "<serviceType>urn:schemas-upnp-org:service:WANIPConnection:1</serviceType>"
                "<controlURL>/ctl/IPConn</controlURL></service></serviceList></device></deviceList>"
                "</device></root>";
        }
        else
        {
            const auto at = connection->data.find("#");
            const auto end = connection->data.find('"', at);
            const auto action = connection->data.substr(at + 1, end - at - 1);
            std::lock_guard lock(mutex_);
            calls_.push_back(action);
            bodies_.push_back(connection->data.substr(connection->data.find("\r\n\r\n") + 4));
            if (const auto it = answers_.find(action); it != answers_.end())
            {
                status = it->second.first;
                body = it->second.second;
            }
            else
            {
                body = "<s:Envelope><s:Body><u:" + action + "Response/></s:Body></s:Envelope>";
            }
        }
        auto& reply = connection->reply;
        reply = "HTTP/1.1 " + std::to_string(status) +
                (status == 200 ? " OK" : " Internal Server Error") + "\r\n";
        if (chunked)
        {
            const auto half = body.size() / 2;
            char sizeA[32];
            char sizeB[32];
            std::snprintf(sizeA, sizeof sizeA, "%zx", half);
            std::snprintf(sizeB, sizeof sizeB, "%zx", body.size() - half);
            reply += "Transfer-Encoding: chunked\r\n\r\n" + std::string(sizeA) + "\r\n" +
                     body.substr(0, half) + "\r\n" + sizeB + "\r\n" + body.substr(half) +
                     "\r\n0\r\n\r\n";
        }
        else
        {
            reply += "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
        }
        asio::async_write(connection->socket,
                          asio::buffer(reply),
                          [connection](const asio::error_code&, std::size_t) {
                              asio::error_code ignored;
                              connection->socket.shutdown(asio::ip::tcp::socket::shutdown_both,
                                                          ignored);
                          });
    }

    asio::io_context io_;
    asio::ip::tcp::acceptor acceptor_;
    std::thread thread_;
    std::mutex mutex_;
    std::map<std::string, std::pair<int, std::string>> answers_;
    std::vector<std::string> calls_;
    std::vector<std::string> bodies_;
};

RouterPortMappingOptions LoopbackOptions(const FakeRouter& router)
{
    RouterPortMappingOptions options;
    options.deviceUrl = router.DescriptionUrl();
    options.allowLoopback = true;
    options.requestTimeoutMs = 2000;
    return options;
}

std::string Fault(int code)
{
    return "<s:Envelope><s:Body><s:Fault><detail><UPnPError><errorCode>" + std::to_string(code) +
           "</errorCode></UPnPError></detail></s:Fault></s:Body></s:Envelope>";
}

TEST(RouterPortMappingTests, ForwardsThePortAndRemovesItAgain)
{
    FakeRouter router;
    router.Answer("GetExternalIPAddress",
                  200,
                  "<s:Envelope><s:Body><u:GetExternalIPAddressResponse>"
                  "<NewExternalIPAddress>85.104.12.7</NewExternalIPAddress>"
                  "</u:GetExternalIPAddressResponse></s:Body></s:Envelope>");
    {
        RouterPortMappingError error = RouterPortMappingError::Refused;
        const auto mapping = RouterPortMapping::Open(27015, LoopbackOptions(router), &error);
        ASSERT_NE(mapping, nullptr);
        EXPECT_EQ(error, RouterPortMappingError::None);
        EXPECT_EQ(mapping->ExternalAddress(), "85.104.12.7");
        EXPECT_EQ(mapping->LocalAddress(), "127.0.0.1");
        EXPECT_EQ(mapping->LeaseSeconds(), 0u);

        const auto bodies = router.Bodies();
        ASSERT_FALSE(bodies.empty());
        EXPECT_NE(bodies[0].find("<NewExternalPort>27015</NewExternalPort>"), std::string::npos);
        EXPECT_NE(bodies[0].find("<NewProtocol>UDP</NewProtocol>"), std::string::npos);
        EXPECT_NE(bodies[0].find("<NewInternalClient>127.0.0.1</NewInternalClient>"),
                  std::string::npos);
    }
    const std::vector<std::string> expected{"AddPortMapping",
                                            "GetExternalIPAddress",
                                            "DeletePortMapping"};
    EXPECT_EQ(router.Calls(), expected);
}

TEST(RouterPortMappingTests, FallsBackToATimedForwarding)
{
    FakeRouter router;
    router.Answer("AddPortMapping", 500, Fault(725));
    RouterPortMappingError error = RouterPortMappingError::None;
    EXPECT_EQ(RouterPortMapping::Open(27015, LoopbackOptions(router), &error), nullptr);
    EXPECT_EQ(error, RouterPortMappingError::Refused);
    const auto bodies = router.Bodies();
    ASSERT_EQ(bodies.size(), 2u);
    EXPECT_NE(bodies[0].find("<NewLeaseDuration>0</NewLeaseDuration>"), std::string::npos);
    EXPECT_NE(bodies[1].find("<NewLeaseDuration>3600</NewLeaseDuration>"), std::string::npos);
}

TEST(RouterPortMappingTests, LeavesAnotherComputersForwardingAlone)
{
    FakeRouter router;
    router.Answer("AddPortMapping", 500, Fault(718));
    router.Answer("GetSpecificPortMappingEntry",
                  200,
                  "<s:Envelope><s:Body><u:R><NewInternalClient>192.168.1.50</NewInternalClient>"
                  "</u:R></s:Body></s:Envelope>");
    RouterPortMappingError error = RouterPortMappingError::None;
    std::string message;
    EXPECT_EQ(RouterPortMapping::Open(27015, LoopbackOptions(router), &error, &message), nullptr);
    EXPECT_EQ(error, RouterPortMappingError::PortTaken);
    EXPECT_FALSE(message.empty());
    for (const auto& call : router.Calls())
        EXPECT_NE(call, "DeletePortMapping");
}

TEST(RouterPortMappingTests, RefusesARouterOutsideTheLocalNetwork)
{
    RouterPortMappingOptions options;
    options.deviceUrl = "http://85.104.12.7:5000/rootDesc.xml";
    RouterPortMappingError error = RouterPortMappingError::None;
    EXPECT_EQ(RouterPortMapping::Open(27015, options, &error), nullptr);
    EXPECT_EQ(error, RouterPortMappingError::NotSupported);
}

} // namespace
} // namespace SagaEngine::Networking
