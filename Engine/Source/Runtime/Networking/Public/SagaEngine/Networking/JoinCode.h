// SPDX-License-Identifier: MPL-2.0
/// @file JoinCode.h
/// @brief A short code that players type to join a server instead of its address.
///
/// A join code is the server's public IPv4 address and UDP port written in
/// Crockford base32, with a check so a mistyped letter is caught. It is not
/// stored anywhere: the code is the address, so anyone with the code can
/// read the address back. No service is needed to make or use one.
///
///   - Default port (27015): 8 letters, written ABCD-EFGH.
///   - Any other port: 11 letters, written ABCD-EFGH-JKL.
///
/// Reading is forgiving: case, spaces and dashes are ignored, O reads as 0
/// and I or L read as 1.

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace SagaEngine::Networking
{

/// The port a join code leaves out. It matches the runtime's default game port.
inline constexpr std::uint16_t kJoinCodeDefaultPort = 27015;

struct JoinCodeAddress
{
    std::string host; ///< Dotted IPv4, like 85.104.12.7.
    std::uint16_t port = kJoinCodeDefaultPort;
};

/// The code for an IPv4 address and port. Empty when host is not a dotted
/// IPv4 address or port is 0.
[[nodiscard]] std::string MakeJoinCode(std::string_view host, std::uint16_t port);

/// The address in a code, or nothing when the text is not a valid code
/// (wrong length, a letter outside the alphabet, or a failed check).
[[nodiscard]] std::optional<JoinCodeAddress> ReadJoinCode(std::string_view code);

} // namespace SagaEngine::Networking
