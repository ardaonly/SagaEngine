// SPDX-License-Identifier: MPL-2.0

#include "SagaEngine/Networking/JoinCode.h"

#include <gtest/gtest.h>

#include <cctype>
#include <random>

namespace SagaEngine::Networking
{
namespace
{

TEST(JoinCodeTests, DefaultPortGivesEightLettersInTwoGroups)
{
    const auto code = MakeJoinCode("85.104.12.7", kJoinCodeDefaultPort);
    ASSERT_EQ(code.size(), 9u);
    EXPECT_EQ(code[4], '-');

    const auto address = ReadJoinCode(code);
    ASSERT_TRUE(address.has_value());
    EXPECT_EQ(address->host, "85.104.12.7");
    EXPECT_EQ(address->port, kJoinCodeDefaultPort);
}

TEST(JoinCodeTests, OtherPortGivesElevenLetters)
{
    const auto code = MakeJoinCode("203.0.113.40", 28000);
    ASSERT_EQ(code.size(), 13u);
    const auto address = ReadJoinCode(code);
    ASSERT_TRUE(address.has_value());
    EXPECT_EQ(address->host, "203.0.113.40");
    EXPECT_EQ(address->port, 28000);
}

TEST(JoinCodeTests, ReadsWhatPeopleType)
{
    const auto code = MakeJoinCode("85.104.12.7", kJoinCodeDefaultPort);
    std::string typed;
    for (const char c : code)
        if (c != '-')
            typed += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    typed.insert(4, " ");
    const auto address = ReadJoinCode(typed);
    ASSERT_TRUE(address.has_value());
    EXPECT_EQ(address->host, "85.104.12.7");

    // O for zero and I or L for one read as the digits.
    std::string lookalike = code;
    for (auto& c : lookalike)
    {
        if (c == '0')
            c = 'O';
        else if (c == '1')
            c = 'l';
    }
    EXPECT_EQ(ReadJoinCode(lookalike)->host, "85.104.12.7");
}

TEST(JoinCodeTests, RoundTripsManyAddresses)
{
    std::mt19937 random(7);
    for (int i = 0; i < 2000; ++i)
    {
        const auto bits = random();
        const std::string host = std::to_string(bits >> 24) + '.' +
                                 std::to_string((bits >> 16) & 255) + '.' +
                                 std::to_string((bits >> 8) & 255) + '.' +
                                 std::to_string(bits & 255);
        const auto port = static_cast<std::uint16_t>(i % 3 == 0 ? kJoinCodeDefaultPort
                                                                : 1 + random() % 65535);
        const auto address = ReadJoinCode(MakeJoinCode(host, port));
        ASSERT_TRUE(address.has_value()) << host << ':' << port;
        EXPECT_EQ(address->host, host);
        EXPECT_EQ(address->port, port);
    }
}

TEST(JoinCodeTests, CatchesMostSingleLetterMistakes)
{
    const std::string alphabet = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
    const auto code = MakeJoinCode("85.104.12.7", kJoinCodeDefaultPort);
    int caught = 0;
    int tried = 0;
    for (std::size_t i = 0; i < code.size(); ++i)
    {
        if (code[i] == '-')
            continue;
        for (const char replacement : alphabet)
        {
            if (replacement == code[i])
                continue;
            std::string wrong = code;
            wrong[i] = replacement;
            ++tried;
            if (!ReadJoinCode(wrong))
                ++caught;
        }
    }
    EXPECT_EQ(caught, tried); // An 8-bit CRC catches every single-letter change here.
}

TEST(JoinCodeTests, RefusesWhatIsNotACode)
{
    EXPECT_FALSE(ReadJoinCode(""));
    EXPECT_FALSE(ReadJoinCode("localhost"));
    EXPECT_FALSE(ReadJoinCode("ABCDEFG"));
    EXPECT_FALSE(ReadJoinCode("ABCD-EFGU")); // U is not in the alphabet.
    EXPECT_TRUE(MakeJoinCode("not an address", 27015).empty());
    EXPECT_TRUE(MakeJoinCode("300.1.1.1", 27015).empty());
    EXPECT_TRUE(MakeJoinCode("1.2.3.4", 0).empty());
}

} // namespace
} // namespace SagaEngine::Networking
