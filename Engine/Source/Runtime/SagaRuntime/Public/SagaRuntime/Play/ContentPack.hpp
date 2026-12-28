// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <system_error>

namespace SagaRuntime::Play
{
/// A read-only store for cooked objects. No file names from the archive
/// are interpreted as paths. UI files, banks and script libraries stay loose.
class ContentPack final
{
public:
    /// Write to private staging only. The caller owns publication and cleanup.
    [[nodiscard]] static std::string Write(const std::filesystem::path& file,
        const std::filesystem::path& objects, const std::set<std::string>& hashes,
        const std::function<bool()>& cancelled = {});
    [[nodiscard]] static std::shared_ptr<const ContentPack> Open(
        const std::filesystem::path& file, const std::filesystem::path& objects,
        std::string_view expectedIndexHash);

    [[nodiscard]] bool Owns(const std::filesystem::path& path) const;
    [[nodiscard]] std::string Read(const std::filesystem::path& path, std::error_code& error) const;
    [[nodiscard]] std::size_t Count() const { return entries_.size(); }

private:
    struct Entry { std::uint64_t offset, size; };
    std::filesystem::path file_;
    std::filesystem::path objects_;
    std::map<std::string, Entry> entries_;
};
} // namespace SagaRuntime::Play
