// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Core/Platform/ProcessPaths.h"

#include <nethost.h>
#include <hostfxr.h>
#include <array>
#include <filesystem>
#include <iostream>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace fs = std::filesystem;

#ifdef _WIN32
int wmain(int argc, wchar_t** argv)
#else
int main(int argc, char** argv)
#endif
{
    if (argc != 5) return 1;
    const auto executable = SagaEngine::Core::CurrentExecutablePath();
    std::error_code error;
    if (!executable.is_absolute() || !fs::equivalent(executable, argv[1], error))
    {
        std::cerr << "Could not locate the running executable " << executable << '\n';
        return 2;
    }

    const get_hostfxr_parameters parameters{sizeof(get_hostfxr_parameters), nullptr, argv[2]};
    std::array<char_t, 4096> path{};
    auto size = path.size();
    if (get_hostfxr_path(path.data(), &size, &parameters) != 0 ||
        !fs::equivalent(path.data(), argv[3], error))
    {
        std::cerr << "nethost did not resolve the staged hostfxr library\n";
        return 3;
    }
#ifdef _WIN32
    auto library = LoadLibraryW(path.data());
    auto symbol = [library](const char* name) { return GetProcAddress(library, name); };
#else
    auto library = dlopen(path.data(), RTLD_NOW | RTLD_LOCAL);
    auto symbol = [library](const char* name) { return dlsym(library, name); };
#endif
    if (!library) return 4;
    auto init = reinterpret_cast<hostfxr_initialize_for_runtime_config_fn>(
        symbol("hostfxr_initialize_for_runtime_config"));
    auto getDelegate = reinterpret_cast<hostfxr_get_runtime_delegate_fn>(
        symbol("hostfxr_get_runtime_delegate"));
    auto close = reinterpret_cast<hostfxr_close_fn>(symbol("hostfxr_close"));
    if (!init || !getDelegate || !close) return 5;
    const hostfxr_initialize_parameters options{sizeof(hostfxr_initialize_parameters), argv[1], argv[2]};
    hostfxr_handle context = nullptr;
    if (init(argv[4], &options, &context) < 0 || !context) return 6;
    void* load = nullptr;
    const auto status = getDelegate(context, hdt_load_assembly_and_get_function_pointer, &load);
    close(context);
    if (status < 0 || !load) return 7;
    std::cout << "Loaded the staged CLR through " << fs::path(path.data()) << '\n';
    return 0;
}
