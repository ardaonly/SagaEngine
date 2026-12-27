// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <SagaEngine/Core/Platform/ProcessPaths.h>

#include <filesystem>
#include <system_error>

namespace SagaSandbox
{

struct SandboxContent
{
    std::filesystem::path fonts;
    std::filesystem::path components;
    std::filesystem::path ui;
};

// Installed builds keep bin/ and content/ together. A build-tree executable
// uses the original files so edits to the UI are visible without reinstalling.
inline SandboxContent ResolveSandboxContent()
{
    const auto exe = SagaEngine::Core::CurrentExecutablePath();
    const auto content = exe.parent_path().parent_path() / "content";
    std::error_code ec;
    if (!exe.empty() && std::filesystem::is_directory(content / "sandbox", ec))
    {
        return {content / "editor/fonts", content / "runtime/ui/components",
                content / "sandbox/ui"};
    }

    const std::filesystem::path engine = SAGA_SANDBOX_SOURCE_ROOT "/Engine";
    return {engine / "Content/Editor/Fonts", engine / "Content/Runtime/UI/Components",
            engine / "Source/Programs/SagaSandbox/Content/UI"};
}

} // namespace SagaSandbox
