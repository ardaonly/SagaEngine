// SPDX-License-Identifier: MPL-2.0
// Windows GUI bootstrapper. Only the private runtime loads the engine and
// its DLLs. No shell, compiler or installed editor is needed to play.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>

#include "JoinServerIds.h"

#include <nlohmann/json.hpp>

#include <charconv>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>

namespace
{
namespace fs = std::filesystem;

constexpr bool ShowConsole(std::string_view mode, bool requested)
{
    return mode == "Always" || (mode == "OnDemand" && requested);
}
static_assert(!ShowConsole("Disabled", false) && !ShowConsole("Disabled", true));
static_assert(!ShowConsole("OnDemand", false) && ShowConsole("OnDemand", true));
static_assert(ShowConsole("Always", false) && ShowConsole("Always", true));

// Quote a single argument for the Windows C runtime, including empty
// arguments, embedded quotes and trailing backslashes.
std::wstring Quote(std::wstring_view value)
{
    std::wstring result = L"\"";
    std::size_t slashes = 0;
    for (const wchar_t c : value)
    {
        if (c == L'\\') { ++slashes; continue; }
        result.append(c == L'"' ? 2 * slashes + 1 : slashes, L'\\');
        result.push_back(c);
        slashes = 0;
    }
    result.append(2 * slashes, L'\\');
    result.push_back(L'"');
    return result;
}

bool editorRun = false;

int Fail(bool headless, const wchar_t* message)
{
    if (!headless && !editorRun)
        MessageBoxW(nullptr, message, L"Could not start the game", MB_ICONERROR | MB_OK);
    else
    {
        char text[512]{};
        const int size = WideCharToMultiByte(CP_UTF8, 0, message, -1, text, sizeof(text), nullptr, nullptr);
        DWORD written{};
        if (size > 1)
            WriteFile(GetStdHandle(STD_ERROR_HANDLE), text, static_cast<DWORD>(size - 1), &written, nullptr);
    }
    return 1;
}

struct JoinInput
{
    std::wstring title;
    wchar_t address[257]{};
    wchar_t name[33]{};
};

constexpr bool ValidAddress(std::wstring_view address)
{
    const auto colon = address.find(L':');
    const auto host = address.substr(0, colon);
    if (host.empty() || host.front() == L'-' || host.find_first_not_of(
        L"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-") != host.npos)
        return false;
    if (colon == address.npos) return true;
    const auto port = address.substr(colon + 1);
    if (port.empty() || port.size() > 5) return false;
    int value = 0;
    for (const auto c : port)
    {
        if (c < L'0' || c > L'9') return false;
        value = value * 10 + (c - L'0');
    }
    return value > 0 && value <= 65535;
}

static_assert(ValidAddress(L"192.168.1.1:65535") && ValidAddress(L"K7Q2-9XMB"));
static_assert(!ValidAddress(L"host:0") && !ValidAddress(L"host:65536") && !ValidAddress(L""));
static_assert(!ValidAddress(L"host --net-server") && !ValidAddress(L":27015"));

INT_PTR CALLBACK JoinDialog(HWND window, UINT message, WPARAM button, LPARAM parameter)
{
    if (message == WM_INITDIALOG)
    {
        SetWindowLongPtrW(window, DWLP_USER, parameter);
        const auto& input = *reinterpret_cast<const JoinInput*>(parameter);
        SetWindowTextW(window, input.title.c_str());
        SendDlgItemMessageW(window, IDC_JOIN_ADDRESS, EM_SETLIMITTEXT, 256, 0);
        SendDlgItemMessageW(window, IDC_JOIN_NAME, EM_SETLIMITTEXT, 32, 0);
        SetDlgItemTextW(window, IDC_JOIN_NAME, L"Player");
        return TRUE;
    }
    if (message != WM_COMMAND) return FALSE;
    if (LOWORD(button) == IDCANCEL) return EndDialog(window, IDCANCEL);
    if (LOWORD(button) != IDOK) return FALSE;
    auto& input = *reinterpret_cast<JoinInput*>(GetWindowLongPtrW(window, DWLP_USER));
    GetDlgItemTextW(window, IDC_JOIN_ADDRESS, input.address, 257);
    GetDlgItemTextW(window, IDC_JOIN_NAME, input.name, 33);
    if (!ValidAddress(input.address))
    {
        SetDlgItemTextW(window, IDC_JOIN_STATUS, L"Enter a code or address. Ports range from 1 to 65535.");
        SetFocus(GetDlgItem(window, IDC_JOIN_ADDRESS));
        return TRUE;
    }
    const int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, input.name, -1, nullptr, 0, nullptr, nullptr);
    if (bytes < 2 || bytes > 33 || std::wstring_view(input.name).find_first_not_of(L" \t") == std::wstring_view::npos)
    {
        SetDlgItemTextW(window, IDC_JOIN_STATUS, L"Enter a player name that fits in 32 UTF-8 bytes.");
        SetFocus(GetDlgItem(window, IDC_JOIN_NAME));
        return TRUE;
    }
    return EndDialog(window, IDOK);
}

struct ServerOptions
{
    int port = 27015;
    int players = 8;
    int range = 0;
    bool openPort = false;
};

bool ReadServerOptions(const fs::path& file, ServerOptions& options)
{
    if (!fs::is_regular_file(file) || fs::file_size(file) > 65536) return false;
    std::ifstream stream(file);
    std::string line;
    while (std::getline(stream, line))
    {
        if (line.empty() || line.front() == '#') continue;
        const auto equal = line.find('=');
        if (equal == line.npos) return false;
        const auto key = line.substr(0, equal);
        const auto value = line.substr(equal + 1);
        if (key == "open-port")
        {
            if (value != "yes" && value != "no") return false;
            options.openPort = value == "yes";
            continue;
        }
        int number{};
        const auto end = value.data() + value.size();
        const auto parsed = std::from_chars(value.data(), end, number);
        if (parsed.ec != std::errc{} || parsed.ptr != end) return false;
        if (key == "port" && number > 0 && number <= 65535) options.port = number;
        else if (key == "max-players" && number > 0 && number <= 64) options.players = number;
        else if (key == "player-range" && number >= 0 && number <= 100000) options.range = number;
        else return false;
    }
    return stream.eof() && !stream.bad();
}

int Launch(int count, wchar_t** args, bool headless)
{
    std::wstring path(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (!length || length >= path.size()) return Fail(headless, L"Cannot locate the game folder.");
    path.resize(length);
    const fs::path executable(path);
    const auto directory = executable.parent_path();
    auto data = directory / L"Data";
    bool join = false;
    bool server = false;
    bool stop = false;
    if (!fs::is_regular_file(data / L"StandaloneRun.saga.json"))
    {
        if (directory.filename() == L"Data" && executable.filename() == L"Join.exe")
        {
            data = directory;
            join = true;
        }
        else if (directory.filename() == L"Server" && directory.parent_path().filename() == L"Data")
        {
            data = directory.parent_path();
            server = executable.filename() == L"Start Server.exe";
            stop = executable.filename() == L"Stop Server.exe";
            if (!server && !stop) return Fail(headless, L"Restore the original server tool name.");
        }
    }
    const auto runtime = data / L"bin/SagaRuntime.exe";
    const auto settings = data / L"StandaloneRun.saga.json";
    if (!fs::is_regular_file(runtime) || !fs::is_regular_file(settings))
        return Fail(headless, L"Keep the game executable and its Data folder together. Extract the full archive.");

    constexpr auto invalid = L"The game launch settings are invalid. Extract a fresh copy of the game.";
    if (fs::file_size(settings) > 65536) return Fail(headless, invalid);
    std::ifstream input(settings, std::ios::binary);
    const auto run = nlohmann::json::parse(input);
    const auto& arguments = run.at("arguments");
    const auto mode = run.at("consoleMode").get<std::string>();
    if (run.at("schemaVersion") != 1 || run.at("executable") != "bin/SagaRuntime.exe" ||
        !arguments.is_array() || arguments.size() != 2 || arguments.at(0) != "--play-envelope" ||
        (mode != "Disabled" && mode != "OnDemand" && mode != "Always"))
        return Fail(headless, invalid);
    const auto relative = arguments.at(1).get<std::string>();
    if (!relative.starts_with("Project/Build/Editor/Play/") ||
        !relative.ends_with("/Transport/local-launch-envelope-v1.json") ||
        relative.find("..") != std::string::npos || relative.find_first_of("\\:") != std::string::npos ||
        relative.find('\0') != std::string::npos)
        return Fail(headless, invalid);
    auto envelope = data / fs::path(relative);
    if (!fs::is_regular_file(envelope)) return Fail(headless, invalid);

    const auto distribution = run.at("distribution").get<std::string>();
    if (distribution != "GameOnly" && distribution != "GameAndServer" &&
        distribution != "DedicatedServer" && distribution != "Client") return Fail(headless, invalid);
    if ((join || server) && distribution != "GameAndServer") return Fail(headless, invalid);
    if (stop && distribution != "GameAndServer" && distribution != "DedicatedServer")
        return Fail(headless, invalid);
    if (server || stop || distribution == "DedicatedServer")
    {
        envelope.replace_filename(L"server-launch-v1.json");
        if (!fs::is_regular_file(envelope)) return Fail(headless, invalid);
    }
    const auto stopFile = envelope.parent_path().parent_path() / L"stop-server-v1.json";
    if (stop)
    {
        if (fs::exists(stopFile)) return 0;
        // The runtime watches for file creation. Never truncate another file.
        HANDLE file = CreateFileW(stopFile.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) return Fail(headless, L"Could not request a server stop.");
        CloseHandle(file);
        return 0;
    }
    join = join || distribution == "Client";
    server = server || distribution == "DedicatedServer";
    bool hasAddress = false;
    bool hasTag = false;
    bool consoleRequested = false;
    std::wstring command = Quote(runtime.native()) + L" --play-envelope " + Quote(envelope.native());
    for (int i = 1; i < count; ++i)
    {
        if (std::wstring_view(args[i]) == L"--console")
        {
            consoleRequested = true;
            continue;
        }
        const std::wstring_view option(args[i]);
        if (server && option == L"--headless") continue;
        if (option == L"--net-join" && i + 1 < count) hasAddress = true;
        if (option == L"--net-output-tag") hasTag = true;
        command += L" " + Quote(args[i]);
    }

    if (join)
    {
        if (!FindResourceW(nullptr, MAKEINTRESOURCEW(IDD_JOIN_SERVER), MAKEINTRESOURCEW(5)))
            return Fail(headless, L"The join dialog is missing. Extract a fresh copy of the game.");
        if (!hasAddress)
        {
            if (headless) return Fail(true, L"Pass --net-join <address> for a headless client.");
            JoinInput fields;
            const auto title = run.at("title").get<std::string>();
            const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, title.c_str(), -1, nullptr, 0);
            if (size <= 0) return Fail(false, invalid);
            fields.title.resize(static_cast<std::size_t>(size));
            MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, title.c_str(), -1, fields.title.data(), size);
            fields.title.pop_back();
            fields.title += L" - Join server";
            const auto result = DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_JOIN_SERVER),
                nullptr, JoinDialog, reinterpret_cast<LPARAM>(&fields));
            if (result == IDCANCEL) return 0;
            if (result != IDOK) return Fail(false, L"Could not open the Join server window.");
            command += L" --net-join " + Quote(fields.address) + L" --player-name " + Quote(fields.name);
        }
        if (!hasTag) command += L" --net-output-tag player-" + std::to_wstring(GetCurrentProcessId());
    }
    if (server)
    {
        ServerOptions options;
        if (!ReadServerOptions(data / L"Server/server-settings.txt", options))
            return Fail(headless, L"Check the values in Data\\Server\\server-settings.txt.");
        if (!editorRun && fs::is_regular_file(stopFile)) fs::remove(stopFile);
        command += L" --headless --net-server " + std::to_wstring(options.port) +
                   L" --net-max-players " + std::to_wstring(options.players) +
                   L" --net-interest " + std::to_wstring(options.range) + L" --net-output-tag server";
        if (options.openPort && !editorRun) command += L" --net-open-port";
        consoleRequested = true;
    }

    // CREATE_NO_WINDOW affects the console only. SW_HIDE would also hide
    // the game's first graphical window. Preserve redirected CI output.
    STARTUPINFOW incoming{};
    GetStartupInfoW(&incoming);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    BOOL inherit = (incoming.dwFlags & STARTF_USESTDHANDLES) != 0;
    if (inherit)
    {
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdInput = incoming.hStdInput;
        startup.hStdOutput = incoming.hStdOutput;
        startup.hStdError = incoming.hStdError;
    }
    DWORD flags = CREATE_NO_WINDOW;
    if (!headless && ShowConsole(mode, consoleRequested))
    {
        flags = AttachConsole(ATTACH_PARENT_PROCESS) ? 0 : CREATE_NEW_CONSOLE;
        if (editorRun)
        {
            startup.dwFlags = 0;
            inherit = FALSE;
        }
    }
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(runtime.c_str(), command.data(), nullptr, nullptr, inherit,
                        flags, nullptr, (data / L"Project").c_str(),
                        &startup, &process))
        return Fail(headless, L"Windows could not start the runtime. Check the files in Data\\bin.");
    CloseHandle(process.hThread);
    DWORD code = 1;
    if (WaitForSingleObject(process.hProcess, INFINITE) == WAIT_OBJECT_0)
        GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hProcess);
    if (server && !editorRun && fs::is_regular_file(stopFile)) fs::remove(stopFile);
    if (code != 0 && !editorRun && !headless && (server || join))
        return Fail(false, server ? L"Could not run the server. Check its UDP port and settings."
                                  : L"Could not join the server. Check the address and try again.");
    return static_cast<int>(code);
}
} // namespace

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int)
{
    int count = 0;
    const auto release = [](wchar_t** argv) { LocalFree(argv); };
    std::unique_ptr<wchar_t*, decltype(release)> args(
        CommandLineToArgvW(GetCommandLineW(), &count), release);
    if (!args) return 1;
    bool headless = false;
    for (int i = 1; i < count; ++i)
    {
        const std::wstring_view option(args.get()[i]);
        if (option == L"--headless") headless = true;
        if (option == L"--export-run") editorRun = true;
    }
    try { return Launch(count, args.get(), headless); }
    catch (...) { return Fail(headless, L"Cannot read the game files. Check the Data folder."); }
}
