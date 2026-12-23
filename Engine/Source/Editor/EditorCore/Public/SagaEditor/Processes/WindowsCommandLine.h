// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace SagaEditor
{
/// Writes one argument so that Windows hands it to the child process exactly
/// as given (the rules CommandLineToArgvW and the C runtime read back).
/// An empty argument becomes "" instead of vanishing, which would shift every
/// argument after it; a path that ends in a backslash keeps its closing quote.
/// Plain on every platform, so the rules are tested everywhere.
[[nodiscard]] std::string QuoteWindowsCommandLineArgument(std::string_view argument);

/// The executable and its arguments as one Windows command line.
[[nodiscard]] std::string BuildWindowsCommandLine(std::string_view executable,
                                                  const std::vector<std::string>& arguments);
} // namespace SagaEditor
