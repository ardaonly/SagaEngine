// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <cstdlib>
#include <filesystem>
#if defined(__APPLE__)
#include <crt_externs.h>
#include <string>
#endif

namespace SagaEditor
{
#ifndef _WIN32
/// Called in a forked tool process before applying its explicit environment.
inline bool ClearToolEnvironment()
{
#if defined(__APPLE__)
    // Darwin has no clearenv. unsetenv may replace the environment array.
    auto** environment = _NSGetEnviron();
    while (*environment && **environment)
    {
        std::string key(**environment);
        const auto separator = key.find('=');
        if (separator == std::string::npos || separator == 0) return false;
        key.resize(separator);
        if (::unsetenv(key.c_str()) != 0) return false;
    }
    return true;
#else
    return ::clearenv() == 0;
#endif
}
#endif

/// Override names are ASCII. Keep path values in the native filesystem encoding.
inline std::filesystem::path EnvironmentPath(const char* name)
{
#ifdef _WIN32
    const auto* value = _wgetenv(std::filesystem::path(name).c_str());
#else
    const auto* value = std::getenv(name);
#endif
    return value && *value ? std::filesystem::path(value) : std::filesystem::path{};
}
/// Both paths must be canonical. Different Windows volumes do not yield
/// a relative path. Equal paths yield "." and are contained.
inline bool ContainsCanonicalToolPath(const std::filesystem::path& root,
                                      const std::filesystem::path& file)
{
    if (!root.is_absolute() || !file.is_absolute()) return false;
    const auto relative = file.lexically_relative(root);
    return !relative.empty() && !relative.is_absolute() && *relative.begin() != "..";
}
} // namespace SagaEditor
