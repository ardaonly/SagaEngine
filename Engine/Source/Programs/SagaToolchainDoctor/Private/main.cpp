// SPDX-License-Identifier: MPL-2.0
#include "SagaEditor/Diagnostics/ToolchainDoctor.h"

#include <iostream>
#include <string_view>

int main(int argc, char** argv)
{
    constexpr auto usage = "Usage: SagaToolchainDoctor [--json] [--product-executable <path>]\n";
    bool json = false;
    std::filesystem::path anchor;
    for (int i = 1; i < argc; ++i)
    {
        const std::string_view option(argv[i]);
        if (option == "--help")
        {
            std::cout << usage;
            return 0;
        }
        if (option == "--json" && !json)
            json = true;
        else if (option == "--product-executable" && anchor.empty() && i + 1 < argc &&
                 *argv[i + 1] && !std::string_view(argv[i + 1]).starts_with("--"))
            anchor = argv[++i];
        else
        {
            std::cerr << usage;
            return 2;
        }
    }
    const auto health = SagaEditor::DiagnoseToolchain(anchor);
    std::cout << (json ? health.ToJson() : health.ToText()) << '\n';
    return health.Severity() == SagaEditor::EditorDiagnosticSeverity::Error ? 1 : 0;
}
