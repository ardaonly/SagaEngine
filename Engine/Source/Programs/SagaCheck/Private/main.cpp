// SPDX-License-Identifier: MPL-2.0
// Saga Check: builds a project the way Play does, plays it headless for a
// moment and lists what would stop Play and what the game leaves out.

#include "SagaEditor/Play/PlayCheck.h"
#include "SagaEditor/Project/SagaProjectKitClient.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>

namespace
{
constexpr auto Usage =
    "Usage: SagaCheck <project.sagaproj> [--json <report.json>] [--play-seconds <1-60>]\n"
    "                 [--product-executable <path to Saga>]\n"
    "Exit codes: 0 plays with nothing left out, 1 Play stops, 2 wrong use,\n"
    "            3 plays but leaves something out.\n";

std::filesystem::path Sibling(const std::filesystem::path& self, const char* name)
{
    auto path = self.parent_path() / name;
#ifdef _WIN32
    path += ".exe";
#endif
    return path;
}
} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv)
#else
int main(int argc, char** argv)
#endif
{
    std::filesystem::path project;
    std::filesystem::path json;
    std::filesystem::path product;
    int seconds = 2;
    for (int i = 1; i < argc; ++i)
    {
        const std::filesystem::path option(argv[i]);
        const bool hasValue = i + 1 < argc;
        if (option == "--help")
        {
            std::cout << Usage;
            return 0;
        }
        if (option == "--json" && hasValue && json.empty()) json = argv[++i];
        else if (option == "--product-executable" && hasValue && product.empty()) product = argv[++i];
        else if (option == "--play-seconds" && hasValue)
        {
            seconds = std::atoi(std::filesystem::path(argv[++i]).string().c_str());
            if (seconds < 1 || seconds > 60)
            {
                std::cerr << Usage;
                return 2;
            }
        }
        else if (project.empty() && option.extension() == ".sagaproj") project = option;
        else
        {
            std::cerr << Usage;
            return 2;
        }
    }
    if (project.empty())
    {
        std::cerr << Usage;
        return 2;
    }
    std::error_code error;
    const auto self = std::filesystem::weakly_canonical(std::filesystem::path(argv[0]), error);
    if (product.empty()) product = Sibling(self, "Saga");

    SagaEditor::EditorDocumentWorkspace workspace(std::make_shared<SagaEditor::SagaProjectKitClient>(
        SagaEditor::ResolveEditorToolchain(product).managedRuntime, std::chrono::minutes(2)));
    if (!workspace.OpenProject(std::filesystem::absolute(project, error)))
    {
        std::cerr << "Saga Check could not open " << project.string() << ".\n";
        for (const auto& problem : workspace.LastOpenDiagnostics())
            std::cerr << "  x " << problem.message << "\n";
        return 1;
    }
    SagaEditor::PlayCheckRequest request;
    request.runtimeExecutable = Sibling(product, "SagaRuntime");
    request.playFor = std::chrono::seconds(seconds);
    request.playSessionId = "saga-check";
    const auto report = SagaEditor::CheckGame(workspace, request);
    workspace.Close();

    std::cout << report.ToText(project.stem().string());
    if (!json.empty())
    {
        std::ofstream out(json, std::ios::binary | std::ios::trunc);
        out << report.ToJson() << "\n";
    }
    if (report.Clean()) return 0;
    return report.played ? 3 : 1;
}
