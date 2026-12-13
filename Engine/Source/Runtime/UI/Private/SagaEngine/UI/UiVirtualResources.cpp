// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/UI/UiTypes.h"
#include "SagaEngine/Resources/VirtualFileSystem.h"

#include <algorithm>
#include <string_view>
#include <utility>

namespace SagaEngine::UI
{
bool UiBackendConfig::IsVirtualResourcePath(const std::filesystem::path& path)
{
    // Virtual roots are independent of the host OS (including Windows drive letters).
    const auto name = path.generic_string();
    return !path.has_root_name() && name.starts_with('/') &&
           ValidateUiResourceName(std::string_view(name).substr(1)).Succeeded();
}

bool UiBackendConfig::ReadVirtualResource(const std::filesystem::path& path,
    std::vector<std::uint8_t>& bytes, std::string& diagnostic) const
{
    bytes.clear();
    if (!virtualFileSystem || !IsVirtualResourcePath(path) ||
        std::find(verifiedResourcePaths.begin(), verifiedResourcePaths.end(), path) ==
            verifiedResourcePaths.end())
    {
        diagnostic = "UI resource is outside the virtual file allowlist.";
        return false;
    }
    auto result = virtualFileSystem->ReadFile(path.generic_string());
    if (!result.Succeeded())
    {
        diagnostic = result.diagnostic.empty() ? "Virtual UI resource read failed."
                                               : std::move(result.diagnostic);
        return false;
    }
    diagnostic.clear();
    bytes = std::move(result.bytes);
    return true;
}
} // namespace SagaEngine::UI
