// SPDX-License-Identifier: MPL-2.0
/// @file ErrorText.cpp
/// @brief English text for operating system errors.

#include "SagaEngine/Core/Platform/ErrorText.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace SagaEngine::Core
{
namespace
{

#ifdef _WIN32
/// Text for the errors file and process code meets most often. Used when
/// Windows has no English message resources (single-language editions).
const char* KnownWindowsErrorText(int code) noexcept
{
    switch (code)
    {
    case ERROR_FILE_NOT_FOUND: return "The file was not found.";
    case ERROR_PATH_NOT_FOUND: return "The folder was not found.";
    case ERROR_ACCESS_DENIED: return "Access is denied.";
    case ERROR_NOT_ENOUGH_MEMORY:
    case ERROR_OUTOFMEMORY: return "There is not enough memory.";
    case ERROR_SHARING_VIOLATION: return "The file is in use by another program.";
    case ERROR_LOCK_VIOLATION: return "Part of the file is locked by another program.";
    case ERROR_HANDLE_DISK_FULL:
    case ERROR_DISK_FULL: return "The disk is full.";
    case ERROR_FILE_EXISTS:
    case ERROR_ALREADY_EXISTS: return "The file already exists.";
    case ERROR_INVALID_NAME: return "The file name, folder name or volume label is not valid.";
    case ERROR_DIR_NOT_EMPTY: return "The folder is not empty.";
    case ERROR_FILENAME_EXCED_RANGE: return "The path is too long.";
    case ERROR_DIRECTORY: return "The folder name is not valid.";
    case ERROR_BROKEN_PIPE: return "The other process closed the connection.";
    case ERROR_NO_DATA: return "The pipe is being closed.";
    case ERROR_BAD_EXE_FORMAT: return "The program is not a valid Windows application.";
    case ERROR_MOD_NOT_FOUND: return "A DLL the program needs was not found.";
    case ERROR_PRIVILEGE_NOT_HELD: return "Windows needs a privilege this account does not have.";
    case ERROR_CANT_ACCESS_FILE: return "The file cannot be accessed.";
    case ERROR_WRITE_PROTECT: return "The disk is write-protected.";
    case ERROR_NOT_READY: return "The device is not ready.";
    default: return nullptr;
    }
}

std::string EnglishSystemMessage(int code)
{
    wchar_t* buffer = nullptr;
    const DWORD flags = FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                        FORMAT_MESSAGE_IGNORE_INSERTS | FORMAT_MESSAGE_MAX_WIDTH_MASK;
    const DWORD length = ::FormatMessageW(flags, nullptr, static_cast<DWORD>(code),
                                          MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US),
                                          reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);
    std::string text;
    if (length != 0 && buffer != nullptr)
    {
        const int bytes = ::WideCharToMultiByte(CP_UTF8, 0, buffer, static_cast<int>(length),
                                                nullptr, 0, nullptr, nullptr);
        if (bytes > 0)
        {
            text.resize(static_cast<std::size_t>(bytes));
            ::WideCharToMultiByte(CP_UTF8, 0, buffer, static_cast<int>(length), text.data(),
                                  bytes, nullptr, nullptr);
        }
    }
    if (buffer != nullptr) ::LocalFree(buffer);

    while (!text.empty() && (text.back() == ' ' || text.back() == '\r' || text.back() == '\n'))
        text.pop_back();
    return text;
}
#endif

} // namespace

std::string ErrorText(const std::error_code& error)
{
    if (!error) return {};

#ifdef _WIN32
    if (error.category() == std::system_category())
    {
        std::string text = EnglishSystemMessage(error.value());
        if (text.empty())
        {
            const char* known = KnownWindowsErrorText(error.value());
            if (known != nullptr) text = known;
        }
        if (text.empty()) text = "Windows error " + std::to_string(error.value()) + ".";
        return text;
    }
#endif

    // generic_category and POSIX system_category come from the C library,
    // which speaks English in Saga's processes (no setlocale call changes
    // LC_MESSAGES). Library categories write their own English text.
    return error.message();
}

} // namespace SagaEngine::Core
