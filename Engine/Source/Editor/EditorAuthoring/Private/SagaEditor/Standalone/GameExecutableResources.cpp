// SPDX-License-Identifier: MPL-2.0
#include "GameExecutableResources.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstring>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <openssl/evp.h>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winver.h>
#endif

namespace SagaEditor
{
namespace
{
using Version = std::array<std::uint16_t, 4>;

bool ParseVersion(std::string_view text, Version& parts)
{
    for (std::size_t i = 0; i < parts.size(); ++i)
    {
        const auto end = text.find('.');
        const auto token = text.substr(0, end);
        if (token.empty() || token.size() > 5) return false;
        const auto parsed = std::from_chars(token.data(), token.data() + token.size(), parts[i]);
        if (parsed.ec != std::errc{} || parsed.ptr != token.data() + token.size()) return false;
        if (end == std::string_view::npos) return i >= 2;
        text.remove_prefix(end + 1);
    }
    return false;
}

#ifdef _WIN32
using Bytes = std::vector<unsigned char>;

// Windows version resources are a tree of length-prefixed, DWORD-aligned
// blocks. Strings count UTF-16 code units. Binary fields count bytes.
class VersionInfo
{
public:
    Bytes data;

    void Append(const void* source, std::size_t size)
    {
        const auto* first = static_cast<const unsigned char*>(source);
        data.insert(data.end(), first, first + size);
    }

    void Align()
    {
        while (data.size() % 4 != 0) data.push_back(0);
    }

    std::size_t Begin(const std::wstring& key, WORD length, WORD type)
    {
        Align();
        const auto at = data.size();
        const WORD header[] = {0, length, type};
        Append(header, sizeof(header));
        Append(key.c_str(), (key.size() + 1) * sizeof(wchar_t));
        Align();
        return at;
    }

    void End(std::size_t at)
    {
        const auto length = static_cast<WORD>(data.size() - at);
        std::memcpy(data.data() + at, &length, sizeof(length));
    }

    void Text(const wchar_t* key, const std::wstring& text)
    {
        const auto at = Begin(key, static_cast<WORD>(text.size() + 1), 1);
        Append(text.c_str(), (text.size() + 1) * sizeof(wchar_t));
        End(at);
    }
};

std::wstring Wide(const std::string& value)
{
    const auto size = static_cast<int>(value.size());
    const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), size, nullptr, 0);
    std::wstring result(count, L'\0');
    if (count) MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), size, result.data(), count);
    return result;
}

Bytes VersionBytes(const GameIdentity& identity, const std::filesystem::path& launcher)
{
    Version parts{};
    if (!ParseVersion(identity.version, parts)) return {};
    VS_FIXEDFILEINFO fixed{};
    fixed.dwSignature = VS_FFI_SIGNATURE;
    fixed.dwStrucVersion = VS_FFI_STRUCVERSION;
    fixed.dwFileVersionMS = fixed.dwProductVersionMS = MAKELONG(parts[1], parts[0]);
    fixed.dwFileVersionLS = fixed.dwProductVersionLS = MAKELONG(parts[3], parts[2]);
    fixed.dwFileFlagsMask = VS_FFI_FILEFLAGSMASK;
    fixed.dwFileOS = VOS_NT_WINDOWS32;
    fixed.dwFileType = VFT_APP;
    VersionInfo info;
    const auto root = info.Begin(L"VS_VERSION_INFO", sizeof(fixed), 0);
    info.Append(&fixed, sizeof(fixed));
    const auto strings = info.Begin(L"StringFileInfo", 0, 1);
    const auto table = info.Begin(L"040904B0", 0, 1);
    const auto title = Wide(identity.title);
    info.Text(L"ProductName", title);
    info.Text(L"FileDescription", title);
    info.Text(L"OriginalFilename", launcher.filename().native());
    info.Text(L"InternalName", launcher.stem().native());
    info.Text(L"FileVersion", Wide(identity.version));
    info.Text(L"ProductVersion", Wide(identity.version));
    if (!identity.company.empty()) info.Text(L"CompanyName", Wide(identity.company));
    info.End(table);
    info.End(strings);
    const auto vars = info.Begin(L"VarFileInfo", 0, 1);
    const WORD locale[] = {0x0409, 1200};
    const auto translation = info.Begin(L"Translation", sizeof(locale), 0);
    info.Append(locale, sizeof(locale));
    info.End(translation);
    info.End(vars);
    info.End(root);
    return std::move(info.data);
}

Bytes DecodeIcon(const std::string& encoded)
{
    if (encoded.empty() || encoded.size() > 512 * 1024 || encoded.size() % 4) return {};
    Bytes png(encoded.size() / 4 * 3);
    int count = EVP_DecodeBlock(png.data(), reinterpret_cast<const unsigned char*>(encoded.data()),
                                static_cast<int>(encoded.size()));
    if (count < 33) return {};
    if (encoded.ends_with('=')) --count;
    if (encoded.ends_with("==")) --count;
    png.resize(static_cast<std::size_t>(count));
    // Require the same 256x256 RGBA PNG that the editor emits. Limit the
    // dimensions before handing a project-provided image to the OS decoder.
    constexpr unsigned char header[] = {137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,
                                        0,0,1,0,0,0,1,0,8,6};
    if (std::memcmp(png.data(), header, sizeof(header)) != 0) return {};
    const auto icon = CreateIconFromResourceEx(png.data(), static_cast<DWORD>(png.size()),
                                               TRUE, 0x00030000, 32, 32, LR_DEFAULTCOLOR);
    if (!icon) return {};
    DestroyIcon(icon);
    return png;
}
#endif
} // namespace

std::string CheckGameIdentity(const GameIdentity& identity)
{
    const auto validText = [](const std::string& value)
    {
        return value.size() <= 256 && std::none_of(value.begin(), value.end(),
            [](unsigned char c) { return c < 32 || c == 127; });
    };
    if (!validText(identity.title) || !validText(identity.company))
        return "Use a shorter game title or studio name without control characters.";
    Version parts{};
    if (!ParseVersion(identity.version, parts))
        return "Enter a version like 1.0.0 or 1.0.0.1. Each number must be between 0 and 65535.";
    if (identity.iconPng.size() > 512 * 1024 || identity.iconPng.size() % 4)
        return "The game icon is invalid. Remove it or choose another image.";
    return {};
}

#ifdef _WIN32
std::string WriteGameResources(const std::filesystem::path& launcher, const GameIdentity& identity)
{
    auto version = VersionBytes(identity, launcher);
    if (version.empty()) return "Invalid game version.";
    auto icon = DecodeIcon(identity.iconPng);
    if (!identity.iconPng.empty() && icon.empty()) return "Could not decode the game icon.";
    // Preserve the engine builder's UTF-8 and long-path application manifest.
    const auto update = BeginUpdateResourceW(launcher.c_str(), FALSE);
    if (!update) return "Could not open the staged game executable for writing.";
    const auto put = [update](WORD type, void* data, DWORD bytes)
    {
        return UpdateResourceW(update, MAKEINTRESOURCEW(type), MAKEINTRESOURCEW(1),
                               0x0409, data, bytes) != FALSE;
    };
    bool ok = put(16, version.data(), static_cast<DWORD>(version.size())); // RT_VERSION
    if (ok && !icon.empty())
    {
        // GRPICONDIR with one 256 px PNG. A dimension byte of zero means 256.
        unsigned char group[20] = {0,0,1,0,1,0, 0,0,0,0,1,0,32,0, 0,0,0,0, 1,0};
        const auto size = static_cast<DWORD>(icon.size());
        std::memcpy(group + 14, &size, sizeof(size));
        ok = put(3, icon.data(), size) && put(14, group, sizeof(group)); // RT_ICON, RT_GROUP_ICON
    }
    if (!EndUpdateResourceW(update, !ok) || !ok)
        return "Windows could not save the game icon and version information.";
    return {};
}
#endif
} // namespace SagaEditor
