// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Scripting/CSharpOutline.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

using namespace SagaEditor;

namespace
{
std::vector<std::string> Labels(const std::vector<CSharpSymbol>& symbols)
{
    std::vector<std::string> labels;
    for (const auto& symbol : symbols) labels.push_back(symbol.label + " " + std::to_string(symbol.line));
    return labels;
}
} // namespace

TEST(CSharpOutlineTests, ListsTheBehaviorTheWayTheSymbolsListShowsIt)
{
    const auto symbols = ReadCSharpOutline(R"cs(using SagaEngine.Scripting;

namespace Blockout
{
/// <summary>Slides up while the player is near.</summary>
public sealed class OpeningDoor : SagaBehavior
{
    private bool closed = true;

    [SagaSetting("m", Min = 0, Max = 10)]
    public float OpeningDistance = 3;

    public void OnStart()
    {
        var local = 2; // not a member
        if (closed) { Console.Beep(); }
    }

    public override void OnUpdate(float deltaTime)
    {
        Self.Rotate(0, 90 * deltaTime, 0);
    }
}
}
)cs");
    EXPECT_EQ(Labels(symbols), (std::vector<std::string>{
        "OpeningDoor 6", "closed 8", "OpeningDistance 11", "OnStart() 13", "OnUpdate(float) 19"}));
    ASSERT_EQ(symbols.size(), 5u);
    EXPECT_EQ(symbols[0].kind, CSharpSymbolKind::Type);
    EXPECT_EQ(symbols[0].depth, 0u);
    EXPECT_EQ(symbols[1].kind, CSharpSymbolKind::Field);
    EXPECT_EQ(symbols[1].depth, 1u);
    EXPECT_EQ(symbols[4].kind, CSharpSymbolKind::Method);
    EXPECT_EQ(symbols[4].name, "OnUpdate");
}

TEST(CSharpOutlineTests, ReadsPropertiesExpressionBodiesAndNestedTypes)
{
    const auto symbols = ReadCSharpOutline(R"cs(public class Score
{
    public int Points { get; private set; }
    public bool Won => Points > 10;
    private List<int> history = new List<int> { 1, 2 };
    public string Name = "a { brace ; in a string";
    /* public int Hidden; */
    public Score(int start, params string[] tags) => Points = start;
    public T Pick<T>(Dictionary<string, T> table, ref int index) where T : class { return null; }

    public struct Entry
    {
        public float time;
    }
}
)cs");
    EXPECT_EQ(Labels(symbols), (std::vector<std::string>{
        "Score 1", "Points 3", "Won 4", "history 5", "Name 6", "Score(int, string[]) 8",
        "Pick(Dictionary<string, T>, int) 9", "Entry 11", "time 13"}));
    ASSERT_EQ(symbols.size(), 9u);
    EXPECT_EQ(symbols[1].kind, CSharpSymbolKind::Property);
    EXPECT_EQ(symbols[2].kind, CSharpSymbolKind::Property);
    EXPECT_EQ(symbols[3].kind, CSharpSymbolKind::Field);
    EXPECT_EQ(symbols[7].kind, CSharpSymbolKind::Type);
    EXPECT_EQ(symbols[7].depth, 1u);
    EXPECT_EQ(symbols[8].depth, 2u);
}

TEST(CSharpOutlineTests, KeepsGoingInCodeThatDoesNotCompile)
{
    const auto symbols = ReadCSharpOutline("public class Half\n{\n    public void Broken(\n    public int after;\n");
    ASSERT_FALSE(symbols.empty());
    EXPECT_EQ(symbols.front().label, "Half");
    EXPECT_TRUE(ReadCSharpOutline("").empty());
    EXPECT_TRUE(ReadCSharpOutline("}}} {{").empty());
}
