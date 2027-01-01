// SPDX-License-Identifier: MPL-2.0
/// @file StandaloneBuildDetail.h
/// @brief The file, hash and JSON helpers the StandaloneBuild*.cpp files share.
///        Private to them.

#pragma once

#include "SagaEditor/Standalone/StandaloneBuildCoordinator.h"
#include "SagaEditor/Standalone/GameExportSettings.h"
#include "GameExecutableResources.h"
#include "SagaEditor/Standalone/NativeAotCompiler.h"
#include "SagaEditor/Project/GenerationPaths.h"
#include "SagaEditor/Play/PlayPreparationPipeline.h"
#include "SagaRuntime/Play/RuntimePlayContracts.hpp"
#include "SagaEngine/Core/Platform/ErrorText.h"
#include "SagaEngine/Core/Platform/ProcessPaths.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <exception>
#include <fstream>
#include <initializer_list>
#include <set>

namespace SagaEditor
{
#ifdef _WIN32
// Embedded in SagaEditorLib from the engine builder's GUI executable.
std::string_view WindowsGameLauncher() noexcept;
#endif

} // namespace SagaEditor

namespace SagaEditor::StandaloneBuildDetail
{
using Json = nlohmann::ordered_json;

inline DocumentDiagnostic Diagnostic(std::string code, std::string message,
                                     std::filesystem::path path = {})
{ return {std::move(code), std::move(message), std::move(path), 0, 0}; }

inline std::string ContentId(std::string_view bytes)
{
    auto hash = HashDocumentBytes(std::string(bytes));
    constexpr std::string_view prefix = "sha256:";
    if (hash.starts_with(prefix)) hash.erase(0, prefix.size());
    return hash;
}

inline bool ReadJson(const std::filesystem::path& path, nlohmann::json& value)
{
    std::ifstream input(path, std::ios::binary);
    if (!input) return false;
    try { value = nlohmann::json::parse(input); return value.is_object(); }
    catch (const nlohmann::json::exception&) { return false; }
}

inline bool Contained(const std::filesystem::path& root, const std::filesystem::path& path)
{
    std::error_code error;
    const auto canonicalRoot = std::filesystem::weakly_canonical(root, error);
    if (error) return false;
    const auto canonicalPath = std::filesystem::weakly_canonical(path, error);
    if (error) return false;
    const auto relative = canonicalPath.lexically_relative(canonicalRoot);
    return !relative.empty() && !relative.is_absolute() && *relative.begin() != "..";
}

} // namespace SagaEditor::StandaloneBuildDetail
