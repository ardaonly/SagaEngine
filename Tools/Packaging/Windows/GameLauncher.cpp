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

#include <nlohmann/json.hpp>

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

int Fail(bool headless, const wchar_t* message)
{
    if (!headless)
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

int Launch(int count, wchar_t** args, bool headless)
{
    std::wstring path(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (!length || length >= path.size()) return Fail(headless, L"Cannot locate the game folder.");
    path.resize(length);
    const auto data = fs::path(path).parent_path() / L"Data";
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
    const auto envelope = data / fs::path(relative);
    if (!fs::is_regular_file(envelope)) return Fail(headless, invalid);

    bool consoleRequested = false;
    std::wstring command = Quote(runtime.native()) + L" --play-envelope " + Quote(envelope.native());
    for (int i = 1; i < count; ++i)
    {
        if (std::wstring_view(args[i]) == L"--console")
        {
            consoleRequested = true;
            continue;
        }
        command += L" " + Quote(args[i]);
    }

    // CREATE_NO_WINDOW affects the console only. SW_HIDE would also hide
    // the game's first graphical window. Preserve redirected CI output.
    STARTUPINFOW incoming{};
    GetStartupInfoW(&incoming);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    const BOOL inherit = (incoming.dwFlags & STARTF_USESTDHANDLES) != 0;
    if (inherit)
    {
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdInput = incoming.hStdInput;
        startup.hStdOutput = incoming.hStdOutput;
        startup.hStdError = incoming.hStdError;
    }
    DWORD flags = CREATE_NO_WINDOW;
    if (ShowConsole(mode, consoleRequested))
        flags = AttachConsole(ATTACH_PARENT_PROCESS) ? 0 : CREATE_NEW_CONSOLE;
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
        if (std::wstring_view(args.get()[i]) == L"--headless") headless = true;
    try { return Launch(count, args.get(), headless); }
    catch (...) { return Fail(headless, L"Cannot read the game files. Check the Data folder."); }
}
