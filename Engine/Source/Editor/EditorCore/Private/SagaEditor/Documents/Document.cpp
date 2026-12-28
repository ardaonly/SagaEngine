// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Documents/Document.h"

#include <openssl/evp.h>

#include <array>
#include <cerrno>
#include <cstdio>
#include <fstream>
#include <iomanip>
#include <memory>
#include <sstream>

#ifdef _WIN32
#include <windows.h>
#endif

namespace SagaEditor
{

namespace
{
std::string FormatDocumentHash(const std::array<unsigned char, 32>& digest)
{
    std::ostringstream out;
    out << "sha256:" << std::hex << std::setfill('0');
    for (const auto byte : digest)
        out << std::setw(2) << static_cast<unsigned int>(byte);
    return out.str();
}
} // namespace

std::string HashDocumentBytes(const std::string& bytes)
{
    std::array<unsigned char, 32> digest{};
    unsigned int size = 0;
    if (EVP_Digest(bytes.data(), bytes.size(), digest.data(), &size, EVP_sha256(), nullptr) != 1 ||
        size != digest.size()) return {};
    return FormatDocumentHash(digest);
}

std::string HashDocumentFile(const std::filesystem::path& path, std::error_code& error)
{
    std::ifstream input(path, std::ios::binary);
    if (!input)
    {
        error = std::make_error_code(std::errc::no_such_file_or_directory);
        return {};
    }
    error = std::make_error_code(std::errc::io_error);
    const std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> context(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    if (!context || EVP_DigestInit_ex(context.get(), EVP_sha256(), nullptr) != 1) return {};
    std::array<char, 64 * 1024> buffer;
    while (input)
    {
        input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const auto bytes = input.gcount();
        if (bytes > 0 && EVP_DigestUpdate(context.get(), buffer.data(),
                static_cast<std::size_t>(bytes)) != 1) return {};
    }
    std::array<unsigned char, 32> digest{};
    unsigned int size = 0;
    if (input.bad() || !input.eof() ||
        EVP_DigestFinal_ex(context.get(), digest.data(), &size) != 1 || size != digest.size()) return {};
    error.clear();
    return FormatDocumentHash(digest);
}

std::string ReadDocumentBytes(const std::filesystem::path& path,
                              std::error_code& error)
{
    error.clear();
    std::ifstream input(path, std::ios::binary);
    if (!input)
    {
        error = std::make_error_code(std::errc::no_such_file_or_directory);
        return {};
    }
    std::ostringstream bytes;
    bytes << input.rdbuf();
    if (input.bad())
        error = std::make_error_code(std::errc::io_error);
    return bytes.str();
}

bool AtomicWriteDocument(const std::filesystem::path& path,
                         const std::string& bytes,
                         const std::string& operationId,
                         std::error_code& error)
{
    error.clear();
    // Operation ids can be 64-digit snapshot hashes; a short digest of the id
    // keeps the temporary name unique per operation without pushing deep
    // generated paths past Windows MAX_PATH.
    const auto operationHash = HashDocumentBytes(operationId);
    const auto digestStart = operationHash.find(':');
    auto temporary = path;
    temporary += ".saga-tmp-" + operationHash.substr(
        digestStart == std::string::npos ? 0 : digestStart + 1, 16);
    {
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        if (!output)
        {
#ifdef _WIN32
            // Name the cause: without LongPathsEnabled Windows rejects any
            // path of MAX_PATH (260) characters or more.
            if (std::filesystem::absolute(temporary).native().size() >= MAX_PATH)
            {
                error = std::make_error_code(std::errc::filename_too_long);
                return false;
            }
#endif
            error = std::make_error_code(std::errc::io_error);
            return false;
        }
        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        output.flush();
        if (!output)
        {
            output.close();
            std::filesystem::remove(temporary);
            error = std::make_error_code(std::errc::io_error);
            return false;
        }
    }
#ifdef _WIN32
    if (!MoveFileExW(temporary.c_str(), path.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    {
        error = std::error_code(static_cast<int>(GetLastError()), std::system_category());
        std::filesystem::remove(temporary);
        return false;
    }
#else
    if (std::rename(temporary.c_str(), path.c_str()) != 0)
    {
        error = std::error_code(errno, std::generic_category());
        std::filesystem::remove(temporary);
        return false;
    }
#endif
    return true;
}

} // namespace SagaEditor
