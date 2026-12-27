// SPDX-License-Identifier: MPL-2.0
/// @file RouterPortMapping.h
/// @brief Asks the home router to forward a UDP port to this computer (UPnP).
///
/// Most home routers accept UPnP Internet Gateway Device requests from the
/// computers on their network. RouterPortMapping finds the router with SSDP,
/// asks it to forward one UDP port to this computer, and reads the router's
/// public address so the server can show a join code. The forwarding is
/// removed again when the object is destroyed.
///
/// It talks only to the local network. It never contacts a service on the
/// internet, and it accepts only routers at private (LAN) addresses.
///
/// It can fail for ordinary reasons: UPnP is switched off on the router,
/// there is no router (a rented server), or another computer already uses
/// the port. Then the player forwards the port by hand, as before.
///
/// Calls block for at most a few seconds. Not thread-safe; use it from one
/// thread at a time.

#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace SagaEngine::Networking
{

struct RouterPortMappingOptions
{
    /// How long to listen for routers answering the search.
    std::uint32_t searchTimeoutMs = 2000;
    /// How long one request to the router may take.
    std::uint32_t requestTimeoutMs = 3000;
    /// The name the router shows for the forwarding.
    std::string description = "Saga game server";
    /// Tests: skip the search and use this device description URL.
    std::string deviceUrl;
    /// Tests: also accept a router on the loopback address.
    bool allowLoopback = false;
};

/// Why Open() could not forward the port.
enum class RouterPortMappingError : std::uint8_t
{
    None,
    NoRouter,     ///< No UPnP router answered on this network.
    NotSupported, ///< A device answered but offers no port forwarding.
    PortTaken,    ///< The router forwards this port to another computer already.
    Refused,      ///< The router answered the request with an error.
    NoAnswer,     ///< The router stopped answering.
};

class RouterPortMapping
{
public:
    ~RouterPortMapping();
    RouterPortMapping(const RouterPortMapping&) = delete;
    RouterPortMapping& operator=(const RouterPortMapping&) = delete;

    /// Forwards UDP `port` on the router to the same port on this computer.
    /// Returns null and fills `error` (and `message`, in words) when it cannot.
    [[nodiscard]] static std::unique_ptr<RouterPortMapping> Open(
        std::uint16_t port,
        const RouterPortMappingOptions& options = {},
        RouterPortMappingError* error = nullptr,
        std::string* message = nullptr);

    /// The router's public IPv4 address, or empty when it would not say.
    [[nodiscard]] const std::string& ExternalAddress() const noexcept { return external_; }
    /// This computer's address on the router's network.
    [[nodiscard]] const std::string& LocalAddress() const noexcept { return local_; }
    [[nodiscard]] std::uint16_t Port() const noexcept { return port_; }
    /// Seconds the forwarding lasts before Renew(); 0 lasts until Close().
    [[nodiscard]] std::uint32_t LeaseSeconds() const noexcept { return lease_; }

    /// Asks again, for routers that only forward for a limited time.
    bool Renew();
    /// Removes the forwarding now. The destructor calls it too.
    void Close();

private:
    RouterPortMapping() = default;

    std::string controlUrl_;
    std::string serviceType_;
    std::string local_;
    std::string external_;
    std::uint16_t port_ = 0;
    std::uint32_t lease_ = 0;
    std::uint32_t requestTimeoutMs_ = 3000;
    std::string description_;
    bool open_ = false;
};

/// A message in words for an error, for the server's window.
[[nodiscard]] const char* RouterPortMappingErrorText(RouterPortMappingError error) noexcept;

/// True for addresses that the internet cannot reach directly: private
/// networks (10/8, 172.16/12, 192.168/16), shared carrier networks (100.64/10,
/// used when the provider puts many homes behind one address), loopback and
/// link-local. A router whose public address is one of these sits behind
/// another router, so forwarding on it alone does not let friends in.
[[nodiscard]] bool IsUnreachableIpv4(std::string_view address) noexcept;

// ─── Pieces, exposed for tests ───────────────────────────────────────────────

namespace RouterPortMappingDetail
{

struct Url
{
    std::string host;
    std::uint16_t port = 80;
    std::string path = "/";
};

/// Splits an http:// URL. https and other schemes are refused.
[[nodiscard]] std::optional<Url> ParseHttpUrl(std::string_view url);
/// Resolves `reference` (absolute URL, absolute path or relative path)
/// against `base`.
[[nodiscard]] std::string ResolveUrl(std::string_view base, std::string_view reference);
/// The LOCATION header of an SSDP answer, or empty.
[[nodiscard]] std::string SsdpLocation(std::string_view answer);

struct Service
{
    std::string serviceType;
    std::string controlUrl; ///< Absolute.
};

/// The WANIPConnection and WANPPPConnection services in a device
/// description, WANIPConnection first, each with its control URL made
/// absolute against the description's URLBase or `descriptionUrl`.
[[nodiscard]] std::vector<Service> FindWanServices(std::string_view xml,
                                                   std::string_view descriptionUrl);
/// The text inside the first <tag>...</tag>, ignoring any namespace prefix.
[[nodiscard]] std::string XmlValue(std::string_view xml, std::string_view tag);
/// The body of an HTTP response, with chunked transfer decoded. Fills `status`.
[[nodiscard]] std::optional<std::string> HttpBody(std::string_view response, int& status);

} // namespace RouterPortMappingDetail

} // namespace SagaEngine::Networking
