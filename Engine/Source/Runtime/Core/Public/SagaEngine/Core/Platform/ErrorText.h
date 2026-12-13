// SPDX-License-Identifier: MPL-2.0
/// @file ErrorText.h
/// @brief English, UTF-8 text for operating system errors.

#pragma once

#include <string>
#include <system_error>

namespace SagaEngine::Core
{

/// Describes `error` in English, in UTF-8.
///
/// `std::error_code::message()` asks Windows for the text in the system
/// language and returns it in the ANSI code page, so a Turkish Windows
/// shows "Sistem belirtilen yolu bulamıyor" with broken letters. Saga's
/// messages are English everywhere; use this instead of `message()`.
/// Windows error codes the system cannot describe in English still read
/// as "Windows error 3".
[[nodiscard]] std::string ErrorText(const std::error_code& error);

} // namespace SagaEngine::Core
