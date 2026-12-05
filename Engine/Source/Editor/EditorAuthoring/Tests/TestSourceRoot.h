// SPDX-License-Identifier: MPL-2.0

#pragma once

#include <algorithm>
#include <filesystem>
#include <initializer_list>

#ifndef SAGA_SOURCE_ROOT
#define SAGA_SOURCE_ROOT "."
#endif

inline std::filesystem::path TestSourceRoot()
{
    const auto configured = std::filesystem::path(SAGA_SOURCE_ROOT);
    if (std::filesystem::is_regular_file(
            configured / "Samples/StarterArena/StarterArena.sagaproj"))
        return configured;

    auto cursor = std::filesystem::current_path();
    for (;;)
    {
        if (std::filesystem::is_regular_file(
                cursor / "Samples/StarterArena/StarterArena.sagaproj"))
            return cursor;
        const auto parent = cursor.parent_path();
        if (parent == cursor)
            break;
        cursor = parent;
    }
    return configured;
}

/// Copies a sample project tree, leaving out the given subtrees (relative to
/// `source`). Tests that need a clean project must skip generated editor state
/// instead of copying and then deleting it: earlier runs leave deep
/// generation paths there that exceed MAX_PATH once rooted in %TEMP% on
/// Windows, so the copy itself would fail.
inline void CopyProjectTree(const std::filesystem::path& source,
                            const std::filesystem::path& destination,
                            std::initializer_list<std::filesystem::path> skipped = {})
{
    namespace fs = std::filesystem;
    fs::create_directories(destination);
    for (auto it = fs::recursive_directory_iterator(source);
         it != fs::recursive_directory_iterator(); ++it)
    {
        const auto relative = it->path().lexically_relative(source);
        if (std::find(skipped.begin(), skipped.end(), relative) != skipped.end())
        {
            if (it->is_directory()) it.disable_recursion_pending();
            continue;
        }
        if (it->is_directory())
            fs::create_directories(destination / relative);
        else
            fs::copy_file(it->path(), destination / relative,
                fs::copy_options::overwrite_existing);
    }
}
