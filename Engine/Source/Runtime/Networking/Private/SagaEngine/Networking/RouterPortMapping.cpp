// SPDX-License-Identifier: MPL-2.0
/// @file RouterPortMapping.cpp
/// @brief UPnP Internet Gateway Device client: SSDP search, device description, SOAP calls.

#include "SagaEngine/Networking/RouterPortMapping.h"

#include <algorithm>
#include <array>
#include <asio.hpp>
#include <cctype>
#include <charconv>
#include <chrono>
#include <functional>
#include <vector>

namespace SagaEngine::Networking
{

using namespace RouterPortMappingDetail;

namespace
{

constexpr std::size_t kMaxResponseBytes = 256 * 1024;
constexpr std::uint32_t kLimitedLeaseSeconds = 3600;
constexpr std::string_view kSsdpAddress = "239.255.255.250";
constexpr std::uint16_t kSsdpPort = 1900;

bool StartsWithNoCase(std::string_view text, std::string_view prefix)
{
    if (text.size() < prefix.size())
        return false;
    for (std::size_t i = 0; i < prefix.size(); ++i)
        if (std::tolower(static_cast<unsigned char>(text[i])) !=
            std::tolower(static_cast<unsigned char>(prefix[i])))
            return false;
    return true;
}

std::string Trim(std::string_view text)
{
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())))
        text.remove_prefix(1);
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
        text.remove_suffix(1);
    return std::string(text);
}

std::string XmlEscape(std::string_view text)
{
    std::string out;
    for (const char c : text)
    {
        switch (c)
        {
        case '&':
            out += "&amp;";
            break;
        case '<':
            out += "&lt;";
            break;
        case '>':
            out += "&gt;";
            break;
        case '"':
            out += "&quot;";
            break;
        default:
            out += c;
        }
    }
    return out;
}

std::optional<std::uint32_t> Ipv4Bits(std::string_view text)
{
    asio::error_code ec;
    const auto address = asio::ip::make_address_v4(std::string(text), ec);
    if (ec)
        return std::nullopt;
    return address.to_uint();
}

bool IsLanIpv4(std::string_view text, bool allowLoopback)
{
    const auto bits = Ipv4Bits(text);
    if (!bits)
        return false;
    const auto in = [&](std::uint32_t net, int prefix) {
        return (*bits >> (32 - prefix)) == (net >> (32 - prefix));
    };
    if (allowLoopback && in(0x7F000000u, 8))
        return true;
    return in(0x0A000000u, 8) || in(0xAC100000u, 12) || in(0xC0A80000u, 16) ||
           in(0x64400000u, 10) || in(0xA9FE0000u, 16);
}

// One HTTP exchange over a fresh connection, with a deadline for the whole of it.
struct HttpExchangeResult
{
    std::string response;
    std::string localAddress;
};

bool ResponseComplete(const std::string& data)
{
    const auto headerEnd = data.find("\r\n\r\n");
    if (headerEnd == std::string::npos)
        return false;
    const std::string_view headers(data.data(), headerEnd);
    std::size_t lineStart = 0;
    while (lineStart < headers.size())
    {
        auto lineEnd = headers.find("\r\n", lineStart);
        if (lineEnd == std::string_view::npos)
            lineEnd = headers.size();
        const auto line = headers.substr(lineStart, lineEnd - lineStart);
        if (StartsWithNoCase(line, "content-length:"))
        {
            std::size_t length = 0;
            const auto value = Trim(line.substr(15));
            const auto [ptr,
                        ec] = std::from_chars(value.data(), value.data() + value.size(), length);
            if (ec == std::errc{} && ptr == value.data() + value.size())
                return data.size() - (headerEnd + 4) >= length;
        }
        if (StartsWithNoCase(line, "transfer-encoding:") &&
            line.find("chunked") != std::string_view::npos)
            return data.size() >= headerEnd + 9 &&
                   data.compare(data.size() - 5, 5, "0\r\n\r\n") == 0;
        lineStart = lineEnd + 2;
    }
    return false; // No length: the server closes the connection when it is done.
}

std::optional<HttpExchangeResult> HttpExchange(const Url& url,
                                               const std::string& request,
                                               std::uint32_t timeoutMs)
{
    asio::error_code ec;
    const auto address = asio::ip::make_address_v4(url.host, ec);
    if (ec)
        return std::nullopt;

    asio::io_context io;
    asio::ip::tcp::socket socket(io);
    HttpExchangeResult result;
    std::array<char, 4096> buffer{};
    bool done = false;

    std::function<void()> readMore = [&] {
        socket.async_read_some(asio::buffer(buffer),
                               [&](const asio::error_code& error, std::size_t size) {
                                   result.response.append(buffer.data(), size);
                                   if (error)
                                   {
                                       done = error == asio::error::eof && !result.response.empty();
                                       return;
                                   }
                                   if (result.response.size() > kMaxResponseBytes)
                                       return;
                                   if (ResponseComplete(result.response))
                                   {
                                       done = true;
                                       return;
                                   }
                                   readMore();
                               });
    };

    socket.async_connect(
        asio::ip::tcp::endpoint(address, url.port), [&](const asio::error_code& error) {
            if (error)
                return;
            asio::error_code localError;
            const auto local = socket.local_endpoint(localError);
            if (!localError)
                result.localAddress = local.address().to_string();
            asio::async_write(socket,
                              asio::buffer(request),
                              [&](const asio::error_code& writeError, std::size_t) {
                                  if (!writeError)
                                      readMore();
                              });
        });

    io.run_for(std::chrono::milliseconds(timeoutMs));
    if (!done)
        return std::nullopt;
    return result;
}

std::string HostHeader(const Url& url)
{
    return url.host + ':' + std::to_string(url.port);
}

std::optional<std::string> HttpGet(std::string_view urlText,
                                   std::uint32_t timeoutMs,
                                   std::string* local = nullptr)
{
    const auto url = ParseHttpUrl(urlText);
    if (!url)
        return std::nullopt;
    const std::string request = "GET " + url->path + " HTTP/1.1\r\nHost: " + HostHeader(*url) +
                                "\r\nConnection: close\r\n\r\n";
    const auto exchange = HttpExchange(*url, request, timeoutMs);
    if (!exchange)
        return std::nullopt;
    int status = 0;
    auto body = HttpBody(exchange->response, status);
    if (!body || status != 200)
        return std::nullopt;
    if (local)
        *local = exchange->localAddress;
    return body;
}

struct SoapAnswer
{
    bool answered = false; ///< False when the router did not answer at all.
    bool ok = false;
    int fault = 0; ///< UPnP errorCode when !ok.
    std::string body;
};

SoapAnswer Soap(const std::string& controlUrl,
                const std::string& serviceType,
                std::string_view action,
                const std::string& arguments,
                std::uint32_t timeoutMs)
{
    SoapAnswer answer;
    const auto url = ParseHttpUrl(controlUrl);
    if (!url)
        return answer;
    const std::string envelope =
        "<?xml version=\"1.0\"?>\r\n"
        "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
        "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body>"
        "<u:" +
        std::string(action) + " xmlns:u=\"" + serviceType + "\">" + arguments +
        "</u:" + std::string(action) + "></s:Body></s:Envelope>\r\n";
    const std::string request = "POST " + url->path + " HTTP/1.1\r\nHost: " + HostHeader(*url) +
                                "\r\nContent-Type: text/xml; charset=\"utf-8\"\r\nSOAPAction: \"" +
                                serviceType + '#' + std::string(action) +
                                "\"\r\nContent-Length: " + std::to_string(envelope.size()) +
                                "\r\nConnection: close\r\n\r\n" + envelope;
    const auto exchange = HttpExchange(*url, request, timeoutMs);
    if (!exchange)
        return answer;
    int status = 0;
    auto body = HttpBody(exchange->response, status);
    if (!body)
        return answer;
    answer.answered = true;
    answer.body = std::move(*body);
    answer.ok = status == 200;
    if (!answer.ok)
    {
        const auto code = XmlValue(answer.body, "errorCode");
        std::from_chars(code.data(), code.data() + code.size(), answer.fault);
    }
    return answer;
}

std::string Argument(std::string_view name, std::string_view value)
{
    return '<' + std::string(name) + '>' + XmlEscape(value) + "</" + std::string(name) + '>';
}

std::string MappingKey(std::uint16_t port)
{
    return Argument("NewRemoteHost", "") + Argument("NewExternalPort", std::to_string(port)) +
           Argument("NewProtocol", "UDP");
}

SoapAnswer AddMapping(const std::string& controlUrl,
                      const std::string& serviceType,
                      std::uint16_t port,
                      const std::string& local,
                      const std::string& description,
                      std::uint32_t lease,
                      std::uint32_t timeoutMs)
{
    const std::string arguments = MappingKey(port) +
                                  Argument("NewInternalPort", std::to_string(port)) +
                                  Argument("NewInternalClient", local) +
                                  Argument("NewEnabled", "1") +
                                  Argument("NewPortMappingDescription", description) +
                                  Argument("NewLeaseDuration", std::to_string(lease));
    return Soap(controlUrl, serviceType, "AddPortMapping", arguments, timeoutMs);
}

// Routers that answered the search, in the order they answered.
std::vector<std::string> SearchForRouters(std::uint32_t timeoutMs, bool allowLoopback)
{
    std::vector<std::string> locations;
    asio::io_context io;
    asio::ip::udp::socket socket(io);
    asio::error_code ec;
    socket.open(asio::ip::udp::v4(), ec);
    if (ec)
        return locations;
    socket.bind(asio::ip::udp::endpoint(asio::ip::address_v4::any(), 0), ec);
    if (ec)
        return locations;
    socket.set_option(asio::ip::multicast::hops(2), ec);

    const asio::ip::udp::endpoint group(asio::ip::make_address_v4(std::string(kSsdpAddress)),
                                        kSsdpPort);
    for (const char* target : {"urn:schemas-upnp-org:device:InternetGatewayDevice:1",
                               "urn:schemas-upnp-org:device:InternetGatewayDevice:2",
                               "urn:schemas-upnp-org:service:WANIPConnection:1",
                               "urn:schemas-upnp-org:service:WANPPPConnection:1"})
    {
        const std::string search = std::string("M-SEARCH * HTTP/1.1\r\nHOST: ") +
                                   std::string(kSsdpAddress) +
                                   ":1900\r\nMAN: \"ssdp:discover\"\r\nMX: 1\r\nST: " + target +
                                   "\r\n\r\n";
        socket.send_to(asio::buffer(search), group, 0, ec);
    }

    std::array<char, 2048> buffer{};
    asio::ip::udp::endpoint sender;
    asio::steady_timer grace(io);
    bool graceStarted = false;
    std::function<void()> receive = [&] {
        socket.async_receive_from(
            asio::buffer(buffer), sender, [&](const asio::error_code& error, std::size_t size) {
                if (error)
                    return;
                const auto location = SsdpLocation(std::string_view(buffer.data(), size));
                const auto url = ParseHttpUrl(location);
                // Only a router on this network, answering for itself.
                if (url && url->host == sender.address().to_string() &&
                    IsLanIpv4(url->host, allowLoopback) &&
                    std::find(locations.begin(), locations.end(), location) == locations.end())
                {
                    locations.push_back(location);
                    if (!graceStarted)
                    {
                        // Give other devices a moment to answer, then stop.
                        graceStarted = true;
                        grace.expires_after(std::chrono::milliseconds(300));
                        grace.async_wait([&](const asio::error_code&) { io.stop(); });
                    }
                }
                receive();
            });
    };
    receive();
    io.run_for(std::chrono::milliseconds(timeoutMs));
    return locations;
}

} // namespace

// ─── Pieces ──────────────────────────────────────────────────────────────────

namespace RouterPortMappingDetail
{

std::optional<Url> ParseHttpUrl(std::string_view text)
{
    if (!StartsWithNoCase(text, "http://"))
        return std::nullopt;
    text.remove_prefix(7);
    const auto slash = text.find('/');
    const auto authority = text.substr(0, slash);
    Url url;
    url.path = slash == std::string_view::npos ? "/" : std::string(text.substr(slash));
    const auto colon = authority.rfind(':');
    url.host = std::string(authority.substr(0, colon));
    if (colon != std::string_view::npos)
    {
        const auto portText = authority.substr(colon + 1);
        unsigned value = 0;
        const auto [ptr, ec] = std::from_chars(portText.data(),
                                               portText.data() + portText.size(),
                                               value);
        if (ec != std::errc{} || ptr != portText.data() + portText.size() || value == 0 ||
            value > 65535)
            return std::nullopt;
        url.port = static_cast<std::uint16_t>(value);
    }
    if (url.host.empty() || url.host.find('@') != std::string::npos)
        return std::nullopt;
    return url;
}

std::string ResolveUrl(std::string_view base, std::string_view reference)
{
    if (StartsWithNoCase(reference, "http://") || StartsWithNoCase(reference, "https://"))
        return std::string(reference);
    const auto url = ParseHttpUrl(base);
    if (!url)
        return {};
    const std::string origin = "http://" + url->host + ':' + std::to_string(url->port);
    if (!reference.empty() && reference.front() == '/')
        return origin + std::string(reference);
    auto directory = url->path.substr(0, url->path.rfind('/') + 1);
    if (directory.empty())
        directory = "/";
    return origin + directory + std::string(reference);
}

std::string SsdpLocation(std::string_view answer)
{
    std::size_t start = 0;
    while (start < answer.size())
    {
        auto end = answer.find("\r\n", start);
        if (end == std::string_view::npos)
            end = answer.size();
        const auto line = answer.substr(start, end - start);
        if (StartsWithNoCase(line, "location:"))
            return Trim(line.substr(9));
        start = end + 2;
    }
    return {};
}

std::string XmlValue(std::string_view xml, std::string_view tag)
{
    // <tag>, or <prefix:tag>, with no attributes.
    std::size_t at = 0;
    while ((at = xml.find(tag, at)) != std::string_view::npos)
    {
        const auto open = xml.rfind('<', at);
        const bool startsTag = open != std::string_view::npos &&
                               (at == open + 1 || xml[at - 1] == ':') &&
                               xml.substr(open, at - open).find_first_of(" />") ==
                                   std::string_view::npos;
        const auto after = at + tag.size();
        if (startsTag && after < xml.size() && xml[after] == '>')
        {
            const auto close = xml.find("</", after);
            if (close == std::string_view::npos)
                return {};
            return Trim(xml.substr(after + 1, close - after - 1));
        }
        at = after;
    }
    return {};
}

std::vector<Service> FindWanServices(std::string_view xml, std::string_view descriptionUrl)
{
    std::string base = XmlValue(xml, "URLBase");
    if (base.empty())
        base = std::string(descriptionUrl);

    std::vector<Service> ip;
    std::vector<Service> ppp;
    std::size_t at = 0;
    while ((at = xml.find("<serviceType>", at)) != std::string_view::npos)
    {
        auto end = xml.find("</service>", at);
        if (end == std::string_view::npos)
            end = xml.size();
        const auto block = xml.substr(at, end - at);
        at = end;
        Service service;
        service.serviceType = XmlValue(block, "serviceType");
        const auto control = XmlValue(block, "controlURL");
        if (control.empty())
            continue;
        service.controlUrl = ResolveUrl(base, control);
        if (service.serviceType.find(":WANIPConnection:") != std::string::npos)
            ip.push_back(service);
        else if (service.serviceType.find(":WANPPPConnection:") != std::string::npos)
            ppp.push_back(service);
    }
    ip.insert(ip.end(), ppp.begin(), ppp.end());
    return ip;
}

std::optional<std::string> HttpBody(std::string_view response, int& status)
{
    status = 0;
    const auto headerEnd = response.find("\r\n\r\n");
    if (headerEnd == std::string_view::npos || !StartsWithNoCase(response, "HTTP/"))
        return std::nullopt;
    const auto space = response.find(' ');
    if (space == std::string_view::npos || space + 4 > headerEnd)
        return std::nullopt;
    std::from_chars(response.data() + space + 1, response.data() + space + 4, status);

    const auto headers = response.substr(0, headerEnd);
    auto body = response.substr(headerEnd + 4);
    bool chunked = false;
    std::size_t lineStart = 0;
    while (lineStart < headers.size())
    {
        auto lineEnd = headers.find("\r\n", lineStart);
        if (lineEnd == std::string_view::npos)
            lineEnd = headers.size();
        const auto line = headers.substr(lineStart, lineEnd - lineStart);
        if (StartsWithNoCase(line, "transfer-encoding:") &&
            line.find("chunked") != std::string_view::npos)
            chunked = true;
        lineStart = lineEnd + 2;
    }
    if (!chunked)
        return std::string(body);

    std::string decoded;
    for (;;)
    {
        const auto lineEnd = body.find("\r\n");
        if (lineEnd == std::string_view::npos)
            return std::nullopt;
        std::size_t size = 0;
        const auto [ptr, ec] = std::from_chars(body.data(), body.data() + lineEnd, size, 16);
        if (ec != std::errc{} || ptr == body.data())
            return std::nullopt;
        body.remove_prefix(lineEnd + 2);
        if (size == 0)
            return decoded;
        if (body.size() < size + 2)
            return std::nullopt;
        decoded.append(body.substr(0, size));
        body.remove_prefix(size + 2);
    }
}

} // namespace RouterPortMappingDetail

// ─── RouterPortMapping ───────────────────────────────────────────────────────

bool IsUnreachableIpv4(std::string_view address) noexcept
{
    const auto bits = Ipv4Bits(address);
    if (!bits)
        return true;
    const auto in = [&](std::uint32_t net, int prefix) {
        return (*bits >> (32 - prefix)) == (net >> (32 - prefix));
    };
    return in(0x0A000000u, 8) || in(0xAC100000u, 12) || in(0xC0A80000u, 16) ||
           in(0x64400000u, 10) || in(0x7F000000u, 8) || in(0xA9FE0000u, 16) || in(0x00000000u, 8);
}

const char* RouterPortMappingErrorText(RouterPortMappingError error) noexcept
{
    switch (error)
    {
    case RouterPortMappingError::None:
        return "no error";
    case RouterPortMappingError::NoRouter:
        return "no router on this network answered (UPnP may be off)";
    case RouterPortMappingError::NotSupported:
        return "the router does not offer port forwarding over UPnP";
    case RouterPortMappingError::PortTaken:
        return "the router already forwards this port to another computer";
    case RouterPortMappingError::Refused:
        return "the router refused to forward the port";
    case RouterPortMappingError::NoAnswer:
        return "the router stopped answering";
    }
    return "unknown";
}

std::unique_ptr<RouterPortMapping> RouterPortMapping::Open(std::uint16_t port,
                                                           const RouterPortMappingOptions& options,
                                                           RouterPortMappingError* error,
                                                           std::string* message)
{
    const auto fail = [&](RouterPortMappingError reason, std::string detail = {}) {
        if (error)
            *error = reason;
        if (message)
            *message = detail.empty() ? RouterPortMappingErrorText(reason) : std::move(detail);
        return std::unique_ptr<RouterPortMapping>();
    };
    if (port == 0)
        return fail(RouterPortMappingError::Refused, "no port to forward");

    std::vector<std::string> locations;
    if (!options.deviceUrl.empty())
        locations.push_back(options.deviceUrl);
    else
        locations = SearchForRouters(options.searchTimeoutMs, options.allowLoopback);
    if (locations.empty())
        return fail(RouterPortMappingError::NoRouter);

    RouterPortMappingError reason = RouterPortMappingError::NotSupported;
    for (const auto& location : locations)
    {
        const auto locationUrl = ParseHttpUrl(location);
        if (!locationUrl || !IsLanIpv4(locationUrl->host, options.allowLoopback))
            continue;
        std::string local;
        const auto description = HttpGet(location, options.requestTimeoutMs, &local);
        if (!description || local.empty())
        {
            reason = RouterPortMappingError::NoAnswer;
            continue;
        }
        for (const auto& service : FindWanServices(*description, location))
        {
            // The control address must be the same device that described itself.
            const auto controlUrl = ParseHttpUrl(service.controlUrl);
            if (!controlUrl || controlUrl->host != locationUrl->host)
                continue;

            std::uint32_t lease = 0;
            auto answer = AddMapping(service.controlUrl,
                                     service.serviceType,
                                     port,
                                     local,
                                     options.description,
                                     lease,
                                     options.requestTimeoutMs);
            if (answer.answered && !answer.ok && answer.fault == 718)
            {
                // Taken. If it is ours from an earlier run, replace it; never someone else's.
                const auto entry = Soap(service.controlUrl,
                                        service.serviceType,
                                        "GetSpecificPortMappingEntry",
                                        MappingKey(port),
                                        options.requestTimeoutMs);
                if (!entry.ok || XmlValue(entry.body, "NewInternalClient") != local)
                {
                    reason = RouterPortMappingError::PortTaken;
                    continue;
                }
                answer = AddMapping(service.controlUrl,
                                    service.serviceType,
                                    port,
                                    local,
                                    options.description,
                                    lease,
                                    options.requestTimeoutMs);
            }
            if (answer.answered && !answer.ok && answer.fault != 718)
            {
                // Some routers forward only for a limited time.
                lease = kLimitedLeaseSeconds;
                answer = AddMapping(service.controlUrl,
                                    service.serviceType,
                                    port,
                                    local,
                                    options.description,
                                    lease,
                                    options.requestTimeoutMs);
            }
            if (!answer.answered)
            {
                reason = RouterPortMappingError::NoAnswer;
                continue;
            }
            if (!answer.ok)
            {
                reason = answer.fault == 718 ? RouterPortMappingError::PortTaken
                                             : RouterPortMappingError::Refused;
                continue;
            }

            std::unique_ptr<RouterPortMapping> mapping(new RouterPortMapping());
            mapping->controlUrl_ = service.controlUrl;
            mapping->serviceType_ = service.serviceType;
            mapping->local_ = local;
            mapping->port_ = port;
            mapping->lease_ = lease;
            mapping->requestTimeoutMs_ = options.requestTimeoutMs;
            mapping->description_ = options.description;
            mapping->open_ = true;
            const auto external = Soap(service.controlUrl,
                                       service.serviceType,
                                       "GetExternalIPAddress",
                                       {},
                                       options.requestTimeoutMs);
            if (external.ok)
            {
                const auto address = XmlValue(external.body, "NewExternalIPAddress");
                if (Ipv4Bits(address))
                    mapping->external_ = address;
            }
            if (error)
                *error = RouterPortMappingError::None;
            if (message)
                message->clear();
            return mapping;
        }
    }
    return fail(reason);
}

RouterPortMapping::~RouterPortMapping()
{
    Close();
}

bool RouterPortMapping::Renew()
{
    if (!open_)
        return false;
    return AddMapping(
               controlUrl_, serviceType_, port_, local_, description_, lease_, requestTimeoutMs_)
        .ok;
}

void RouterPortMapping::Close()
{
    if (!open_)
        return;
    open_ = false;
    (void)Soap(
        controlUrl_, serviceType_, "DeletePortMapping", MappingKey(port_), requestTimeoutMs_);
}

} // namespace SagaEngine::Networking
