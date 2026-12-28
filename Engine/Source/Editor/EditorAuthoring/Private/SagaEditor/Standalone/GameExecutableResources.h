// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEditor/Performance/BuildProfiles.h"

namespace SagaEditor
{
[[nodiscard]] std::string CheckGameIdentity(const GameIdentity& identity);

#ifdef _WIN32
/// Applies version and icon resources to the unpublished game launcher only.
[[nodiscard]] std::string WriteGameResources(const std::filesystem::path& launcher,
                                            const GameIdentity& identity);
#endif
} // namespace SagaEditor
