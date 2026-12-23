// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Processes/WindowsCommandLine.h"

namespace SagaEditor
{
std::string QuoteWindowsCommandLineArgument(std::string_view argument)
{
    if (!argument.empty() && argument.find_first_of(" \t\n\v\"") == std::string_view::npos)
        return std::string(argument);

    std::string quoted = "\"";
    std::size_t slashes = 0;
    for (const char character : argument)
    {
        if (character == '\\')
        {
            ++slashes;
            continue;
        }
        if (character == '"')
        {
            // Every backslash before a quote is doubled, then the quote escaped.
            quoted.append(slashes * 2 + 1, '\\');
            quoted.push_back('"');
        }
        else
        {
            quoted.append(slashes, '\\');
            quoted.push_back(character);
        }
        slashes = 0;
    }
    // Backslashes before the closing quote are doubled so it stays a quote.
    quoted.append(slashes * 2, '\\');
    quoted.push_back('"');
    return quoted;
}

std::string BuildWindowsCommandLine(std::string_view executable,
                                    const std::vector<std::string>& arguments)
{
    std::string command = QuoteWindowsCommandLineArgument(executable);
    for (const auto& argument : arguments)
        command += " " + QuoteWindowsCommandLineArgument(argument);
    return command;
}
} // namespace SagaEditor
