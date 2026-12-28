// SPDX-License-Identifier: MPL-2.0
#include "SagaRuntime/Play/ContentPack.hpp"
#include "SagaRuntime/Play/RuntimePlayContracts.hpp"

#include <fstream>

namespace SagaRuntime::Play
{
namespace
{
namespace fs = std::filesystem;
// Eight magic bytes, little-endian u64 count, then sorted records of
// 64 lowercase hex digits and a little-endian u64 size. Payloads follow
// without gaps in the same order. Offsets are calculated by the reader.
constexpr std::string_view Magic = "GCPACK01";
constexpr std::uint64_t MaxEntries = 262144;
constexpr std::uint64_t MaxObjectBytes = 512ULL * 1024 * 1024;
constexpr std::uint64_t RecordSize = 72;

void AppendSize(std::string& index, std::uint64_t value)
{
    for (unsigned i = 0; i < 8; ++i)
        index.push_back(static_cast<char>((value >> (8 * i)) & 255U));
}

std::uint64_t SizeAt(std::string_view bytes, std::size_t start)
{
    std::uint64_t value = 0;
    for (unsigned i = 0; i < 8; ++i)
        value |= std::uint64_t{static_cast<unsigned char>(bytes[start + i])} << (8 * i);
    return value;
}

std::string ReadRange(const fs::path& path, std::uint64_t offset, std::uint64_t size)
{
    std::ifstream input(path, std::ios::binary);
    if (!input || !input.seekg(static_cast<std::streamoff>(offset))) return {};
    std::string bytes(static_cast<std::size_t>(size), '\0');
    if (!input.read(bytes.data(), static_cast<std::streamsize>(size))) return {};
    return bytes;
}
} // namespace

std::string ContentPack::Write(const fs::path& file, const fs::path& objects,
                               const std::set<std::string>& hashes,
                               const std::function<bool()>& cancelled)
{
    if (hashes.empty() || hashes.size() > MaxEntries) return {};
    std::string index(Magic);
    AppendSize(index, hashes.size());
    std::error_code error;
    for (const auto& hash : hashes)
    {
        if (cancelled && cancelled()) return {};
        if (!IsSha256(hash)) return {};
        const auto source = objects / (hash.substr(7) + ".json");
        if (!fs::is_regular_file(fs::symlink_status(source, error)) || error) return {};
        const auto size = fs::file_size(source, error);
        if (error || !size || size > MaxObjectBytes) return {};
        index.append(hash, 7);
        AppendSize(index, size);
    }
    std::ofstream output(file, std::ios::binary | std::ios::trunc);
    if (!output.write(index.data(), static_cast<std::streamsize>(index.size()))) return {};
    std::size_t position = 16;
    for (const auto& hash : hashes)
    {
        if (cancelled && cancelled()) return {};
        const auto bytes = ReadRange(objects / (hash.substr(7) + ".json"), 0,
                                     SizeAt(index, position + 64));
        if (bytes.empty() || Sha256Bytes(bytes) != hash ||
            !output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()))) return {};
        position += RecordSize;
    }
    output.close();
    return output ? Sha256Bytes(index) : std::string{};
}

std::shared_ptr<const ContentPack> ContentPack::Open(
    const fs::path& file, const fs::path& objects, std::string_view expectedIndexHash)
{
    std::error_code error;
    if (!IsSha256(expectedIndexHash) || !fs::is_regular_file(fs::symlink_status(file, error)) || error)
        return {};
    const auto length = fs::file_size(file, error);
    if (error || length < 16) return {};
    auto index = ReadRange(file, 0, 16);
    if (index.size() != 16 || !index.starts_with(Magic)) return {};
    const auto count = SizeAt(index, 8);
    if (count == 0 || count > MaxEntries || count > (length - 16) / RecordSize) return {};
    index += ReadRange(file, 16, count * RecordSize);
    if (index.size() != 16 + count * RecordSize || Sha256Bytes(index) != expectedIndexHash) return {};

    auto pack = std::make_shared<ContentPack>();
    pack->file_ = file;
    pack->objects_ = objects.lexically_normal();
    std::uint64_t offset = index.size();
    std::string previous;
    for (std::size_t position = 16; position < index.size(); position += RecordSize)
    {
        const auto digest = index.substr(position, 64);
        const auto size = SizeAt(index, position + 64);
        if (!IsSha256("sha256:" + digest) || digest <= previous ||
            size == 0 || size > MaxObjectBytes || size > length - offset) return {};
        pack->entries_.emplace(digest, Entry{offset, size});
        previous = digest;
        offset += size;
    }
    if (offset != length) return {};
    return pack;
}

bool ContentPack::Owns(const fs::path& path) const
{
    return path.lexically_normal().parent_path() == objects_;
}

std::string ContentPack::Read(const fs::path& path, std::error_code& error) const
{
    error = std::make_error_code(std::errc::invalid_argument);
    if (!Owns(path) || path.extension() != ".json") return {};
    const auto digest = path.stem().string();
    const auto found = entries_.find(digest);
    if (found == entries_.end()) return {};
    auto bytes = ReadRange(file_, found->second.offset, found->second.size);
    if (bytes.empty() || Sha256Bytes(bytes) != "sha256:" + digest)
    {
        error = std::make_error_code(std::errc::io_error);
        return {};
    }
    error.clear();
    return bytes;
}
} // namespace SagaRuntime::Play
