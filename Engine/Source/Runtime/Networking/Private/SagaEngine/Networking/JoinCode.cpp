// SPDX-License-Identifier: MPL-2.0
/// @file JoinCode.cpp
/// @brief Join codes: an IPv4 address and port in Crockford base32 with a check.

#include "SagaEngine/Networking/JoinCode.h"

#include <array>
#include <charconv>

namespace SagaEngine::Networking
{
namespace
{

constexpr std::string_view kAlphabet = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";

// Short code: 32 address bits and an 8-bit check, 40 bits in 8 letters.
// Long code: 32 address bits, 16 port bits and a 7-bit check, 55 bits in 11.
constexpr std::size_t kShortLetters = 8;
constexpr std::size_t kLongLetters = 11;

std::uint8_t Crc8(const std::uint8_t* bytes, std::size_t size)
{
    std::uint8_t crc = 0x5A; // Not zero, so 0.0.0.0 does not code to all zeros.
    for (std::size_t i = 0; i < size; ++i)
    {
        crc ^= bytes[i];
        for (int bit = 0; bit < 8; ++bit)
            crc = static_cast<std::uint8_t>((crc & 0x80) ? (crc << 1) ^ 0x07 : (crc << 1));
    }
    return crc;
}

std::optional<std::array<std::uint8_t, 4>> ParseIpv4(std::string_view text)
{
    std::array<std::uint8_t, 4> bytes{};
    std::size_t start = 0;
    for (std::size_t part = 0; part < 4; ++part)
    {
        const auto end = part == 3 ? text.size() : text.find('.', start);
        if (end == std::string_view::npos || end == start || end - start > 3)
            return std::nullopt;
        unsigned value = 0;
        const auto* first = text.data() + start;
        const auto* last = text.data() + end;
        const auto [ptr, ec] = std::from_chars(first, last, value);
        if (ec != std::errc{} || ptr != last || value > 255)
            return std::nullopt;
        bytes[part] = static_cast<std::uint8_t>(value);
        start = end + 1;
    }
    return bytes;
}

int LetterValue(char c)
{
    if (c >= 'a' && c <= 'z')
        c = static_cast<char>(c - 'a' + 'A');
    if (c == 'O')
        c = '0';
    if (c == 'I' || c == 'L')
        c = '1';
    const auto at = kAlphabet.find(c);
    return at == std::string_view::npos ? -1 : static_cast<int>(at);
}

std::string Group(const std::string& letters)
{
    std::string text;
    for (std::size_t i = 0; i < letters.size(); ++i)
    {
        if (i > 0 && i % 4 == 0)
            text += '-';
        text += letters[i];
    }
    return text;
}

} // namespace

std::string MakeJoinCode(std::string_view host, std::uint16_t port)
{
    const auto address = ParseIpv4(host);
    if (!address || port == 0)
        return {};

    std::array<std::uint8_t, 6> bytes{(*address)[0],
                                      (*address)[1],
                                      (*address)[2],
                                      (*address)[3],
                                      static_cast<std::uint8_t>(port >> 8),
                                      static_cast<std::uint8_t>(port & 0xFF)};
    std::uint64_t bits = 0;
    for (std::size_t i = 0; i < 4; ++i)
        bits = (bits << 8) | bytes[i];

    std::size_t letters = kShortLetters;
    if (port == kJoinCodeDefaultPort)
    {
        bits = (bits << 8) | Crc8(bytes.data(), 4);
    }
    else
    {
        letters = kLongLetters;
        bits = (bits << 16) | port;
        bits = (bits << 7) | (Crc8(bytes.data(), 6) >> 1);
    }

    std::string code(letters, '0');
    for (std::size_t i = 0; i < letters; ++i)
    {
        code[letters - 1 - i] = kAlphabet[bits & 31];
        bits >>= 5;
    }
    return Group(code);
}

std::optional<JoinCodeAddress> ReadJoinCode(std::string_view code)
{
    std::uint64_t bits = 0;
    std::size_t letters = 0;
    for (const char c : code)
    {
        if (c == '-' || c == ' ')
            continue;
        const int value = LetterValue(c);
        if (value < 0 || ++letters > kLongLetters)
            return std::nullopt;
        bits = (bits << 5) | static_cast<std::uint64_t>(value);
    }
    if (letters != kShortLetters && letters != kLongLetters)
        return std::nullopt;

    std::array<std::uint8_t, 6> bytes{};
    std::uint16_t port = kJoinCodeDefaultPort;
    if (letters == kShortLetters)
    {
        const auto check = static_cast<std::uint8_t>(bits & 0xFF);
        const auto address = static_cast<std::uint32_t>(bits >> 8);
        for (std::size_t i = 0; i < 4; ++i)
            bytes[i] = static_cast<std::uint8_t>(address >> (24 - 8 * i));
        if (Crc8(bytes.data(), 4) != check)
            return std::nullopt;
    }
    else
    {
        const auto check = static_cast<std::uint8_t>(bits & 0x7F);
        port = static_cast<std::uint16_t>((bits >> 7) & 0xFFFF);
        const auto address = static_cast<std::uint32_t>(bits >> 23);
        for (std::size_t i = 0; i < 4; ++i)
            bytes[i] = static_cast<std::uint8_t>(address >> (24 - 8 * i));
        bytes[4] = static_cast<std::uint8_t>(port >> 8);
        bytes[5] = static_cast<std::uint8_t>(port & 0xFF);
        // A long code never holds the default port; that one has a short code.
        if ((Crc8(bytes.data(), 6) >> 1) != check || port == 0 || port == kJoinCodeDefaultPort)
            return std::nullopt;
    }

    JoinCodeAddress result;
    result.port = port;
    result.host = std::to_string(bytes[0]) + '.' + std::to_string(bytes[1]) + '.' +
                  std::to_string(bytes[2]) + '.' + std::to_string(bytes[3]);
    return result;
}

} // namespace SagaEngine::Networking
