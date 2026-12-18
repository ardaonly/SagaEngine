// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/UI/UiTextCatalog.h"
#include <gtest/gtest.h>

namespace
{
using namespace SagaEngine::UI;

TEST(UiTextCatalog, FallbackAndMissingAreDistinctAndDoNotModifyTheTable)
{
    const UiMessages messages{{"resume", {{"en", "Resume"}, {"tr", "Devam"}}},
                              {"exit", {{"en", "Exit"}}}};
    const UiTextCatalogView catalog{messages, "en"};
    EXPECT_EQ(catalog.Resolve("resume", "tr").text, "Devam");
    EXPECT_EQ(catalog.Resolve("resume", "").text, "Resume");
    EXPECT_EQ(catalog.Resolve("exit", "tr").text, "Exit");
    EXPECT_EQ(catalog.Resolve("exit", "tr").status, UiTextStatus::Fallback);
    EXPECT_EQ(catalog.Resolve("unknown", "tr").status, UiTextStatus::Missing);
    EXPECT_EQ(messages.size(), 2u);
}

TEST(UiTextCatalog, SubstitutionIsNamedAndNeverEvaluatesInsertedText)
{
    const std::string label = "<b>{label}</b>";
    EXPECT_EQ(FormatUiText("{label} {value} {label}", label, "label"), label + " {value} " + label);
    EXPECT_EQ(FormatUiText("{value:duration}", -0.1), "00:00");
    EXPECT_EQ(FormatUiText("{value:duration}", 0.01), "00:01");
    EXPECT_EQ(FormatUiText("{value:duration}", 59.9), "01:00");
    EXPECT_EQ(FormatUiText("{value:duration}", 3600), "60:00");
    EXPECT_EQ(FormatUiText("{value} {value:core|cores}", 0), "0 cores");
    EXPECT_EQ(FormatUiText("{value} {value:core|cores}", 1), "1 core");
    EXPECT_EQ(FormatUiText("{value} {value:core|cores}", 2), "2 cores");
}
} // namespace
