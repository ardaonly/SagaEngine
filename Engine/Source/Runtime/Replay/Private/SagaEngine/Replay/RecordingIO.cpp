// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Replay/Detail/RecordingIO.h"

#include <array>
#include <fstream>

namespace SagaEngine::Replay::Detail
{
void Put32(std::span<uint8_t> out, size_t offset, uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i) out[offset + i] = static_cast<uint8_t>(value >> (8 * i));
}

uint32_t Get32(std::span<const uint8_t> in, size_t offset)
{
    uint32_t value = 0;
    for (unsigned i = 0; i < 4; ++i) value |= uint32_t{in[offset + i]} << (8 * i);
    return value;
}

uint32_t Checksum(std::span<const uint8_t> bytes)
{
    static constexpr auto table = [] {
        std::array<uint32_t, 256> entries{};
        for (uint32_t i = 0; i < entries.size(); ++i)
        {
            auto crc = i;
            for (unsigned j = 0; j < 8; ++j)
                crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0u);
            entries[i] = crc;
        }
        return entries;
    }();
    uint32_t crc = UINT32_MAX;
    for (auto byte : bytes) crc = table[(crc ^ byte) & 255u] ^ (crc >> 8);
    return ~crc;
}

bool WriteRecording(const std::filesystem::path& file, std::span<const uint8_t> bytes, bool replace)
{
    namespace fs = std::filesystem;
    if (file.filename().empty() || bytes.empty()) return false;
    std::error_code error;
    auto staging = file;
    staging += ".writing";
    if (!fs::create_directory(staging, error)) return false;
    const auto temp = staging / "capture.tmp";
    std::ofstream out(temp, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    out.close();
    if (out)
    {
        if (replace) fs::rename(temp, file, error);
        else fs::create_hard_link(temp, file, error); // publish only if the name is still free
    }
    const bool saved = out && !error;
    if (!saved || !replace) fs::remove(temp, error);
    fs::remove(staging, error);
    return saved;
}

ReadResult ReadRecording(const std::filesystem::path& file, std::size_t maxBytes,
                         std::vector<uint8_t>& bytes)
{
    std::ifstream in(file, std::ios::binary | std::ios::ate);
    if (!in) return ReadResult::IoError;
    const auto length = static_cast<std::streamoff>(in.tellg());
    if (length < 0) return ReadResult::IoError;
    if (static_cast<std::uintmax_t>(length) > maxBytes) return ReadResult::TooLarge;
    bytes.resize(static_cast<std::size_t>(length));
    in.seekg(0);
    if ((!bytes.empty() && !in.read(reinterpret_cast<char*>(bytes.data()), length)) ||
        in.peek() != std::char_traits<char>::eof() || in.bad())
        return ReadResult::IoError;
    return ReadResult::Ok;
}
} // namespace SagaEngine::Replay::Detail
