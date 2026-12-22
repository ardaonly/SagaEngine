// SPDX-License-Identifier: MPL-2.0
#include "SagaEditor/Diagnostics/ToolchainDoctor.h"

#include <iostream>

#ifdef _WIN32
int wmain(int argc, wchar_t** argv)
#else
int main(int argc, char** argv)
#endif
{
    constexpr auto usage = "Usage: SagaToolchainDoctor [--json] [--product-executable <path>]\n";
    bool json = false;
    std::filesystem::path anchor;
    for (int i = 1; i < argc; ++i)
    {
        const std::filesystem::path option(argv[i]);
        if (option == "--help")
        {
            std::cout << usage;
            return 0;
        }
        if (option == "--json" && !json)
            json = true;
        else if (option == "--product-executable" && anchor.empty() && i + 1 < argc &&
                 *argv[i + 1] && !(argv[i + 1][0] == '-' && argv[i + 1][1] == '-'))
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
