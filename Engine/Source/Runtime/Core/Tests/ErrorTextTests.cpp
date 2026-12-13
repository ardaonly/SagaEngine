// SPDX-License-Identifier: MPL-2.0

#include "SagaEngine/Core/Platform/ErrorText.h"

#include <gtest/gtest.h>

#include <filesystem>

namespace
{

bool IsAscii(const std::string& text)
{
    for (const unsigned char c : text)
        if (c >= 0x80) return false;
    return true;
}

} // namespace

TEST(ErrorTextTests, NoErrorHasNoText)
{
    EXPECT_TRUE(SagaEngine::Core::ErrorText(std::error_code{}).empty());
}

TEST(ErrorTextTests, MissingFolderReadsInEnglish)
{
    std::error_code error;
    (void)std::filesystem::directory_iterator(
        std::filesystem::temp_directory_path() / "saga-error-text-missing" / "nested", error);
    ASSERT_TRUE(error);

    const std::string text = SagaEngine::Core::ErrorText(error);
    EXPECT_FALSE(text.empty());
    // English system text is plain ASCII; a Turkish one ("bulamıyor")
    // is not, whichever code page it arrives in.
    EXPECT_TRUE(IsAscii(text)) << text;
}

#ifdef _WIN32
TEST(ErrorTextTests, UnknownWindowsCodeNamesTheNumber)
{
    const std::error_code error(0x2FFFFFFF, std::system_category());
    EXPECT_EQ(SagaEngine::Core::ErrorText(error), "Windows error 805306367.");
}

TEST(ErrorTextTests, AccessDeniedHasEnglishText)
{
    const std::error_code error(5, std::system_category());
    EXPECT_EQ(SagaEngine::Core::ErrorText(error), "Access is denied.");
}
#endif
