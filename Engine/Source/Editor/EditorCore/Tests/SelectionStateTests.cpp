// SPDX-License-Identifier: MPL-2.0
/// @file SelectionStateTests.cpp
/// @brief Unit tests for editor selection filtering and history helpers.

#include "SagaEditor/Selection/SelectionFilter.h"
#include "SagaEditor/Selection/SelectionHistory.h"
#include "SagaEditor/Selection/SelectionManager.h"

#include <gtest/gtest.h>

#include <vector>

namespace
{

using SagaEditor::SelectableId;
using SagaEditor::SelectionFilter;
using SagaEditor::SelectionHistory;

TEST(EditorSelectionFilterTest, AcceptsEveryIdWhenPredicateIsEmpty)
{
    SelectionFilter filter;
    const std::vector<SelectableId> ids{4, 2, 8, 1};

    EXPECT_EQ(filter.Filter(ids), ids);
    EXPECT_TRUE(filter.Passes(42));
}

TEST(EditorSelectionFilterTest, AppliesPredicateWithoutReorderingInput)
{
    SelectionFilter filter;
    filter.SetPredicate(
        [](SelectableId id)
        {
            return (id % 2) == 0;
        });

    const std::vector<SelectableId> ids{7, 2, 4, 5, 8};
    const std::vector<SelectableId> expected{2, 4, 8};

    EXPECT_EQ(filter.Filter(ids), expected);
    EXPECT_FALSE(filter.Passes(7));
    EXPECT_TRUE(filter.Passes(8));
}

TEST(EditorSelectionHistoryTest, EmptyHistoryIsStableAndNonNavigable)
{
    SelectionHistory history;

    EXPECT_FALSE(history.CanGoBack());
    EXPECT_FALSE(history.CanGoForward());
    EXPECT_TRUE(history.GoBack().empty());
    EXPECT_TRUE(history.GoForward().empty());
}

TEST(EditorSelectionHistoryTest, NavigatesBackAndForwardThroughSnapshots)
{
    SelectionHistory history;
    history.Push({1});
    history.Push({2, 3});
    history.Push({4});

    EXPECT_TRUE(history.CanGoBack());
    EXPECT_EQ(history.GoBack(), (std::vector<SelectableId>{2, 3}));
    EXPECT_EQ(history.GoBack(), (std::vector<SelectableId>{1}));
    EXPECT_FALSE(history.CanGoBack());

    EXPECT_TRUE(history.CanGoForward());
    EXPECT_EQ(history.GoForward(), (std::vector<SelectableId>{2, 3}));
    EXPECT_EQ(history.GoForward(), (std::vector<SelectableId>{4}));
    EXPECT_FALSE(history.CanGoForward());
}

TEST(EditorSelectionHistoryTest, PushAfterBackDiscardsForwardBranch)
{
    SelectionHistory history;
    history.Push({1});
    history.Push({2});
    history.Push({3});

    EXPECT_EQ(history.GoBack(), (std::vector<SelectableId>{2}));
    history.Push({9});

    EXPECT_FALSE(history.CanGoForward());
    EXPECT_EQ(history.GoBack(), (std::vector<SelectableId>{2}));
    EXPECT_EQ(history.GoForward(), (std::vector<SelectableId>{9}));
}

TEST(EditorSelectionHistoryTest, DuplicateCurrentSelectionDoesNotCreateEntry)
{
    SelectionHistory history;
    history.Push({1, 2});
    history.Push({1, 2});

    EXPECT_FALSE(history.CanGoBack());
    EXPECT_FALSE(history.CanGoForward());
    EXPECT_EQ(history.GoBack(), (std::vector<SelectableId>{1, 2}));
}

TEST(EditorSelectionManagerTest, PickingKeepsSelectionOrderAndNotifiesOnlyOnChanges)
{
    SagaEditor::SelectionManager selection;
    using Mode = SagaEditor::SelectionManager::PickMode;
    int calls = 0;
    const auto subscription = selection.Subscribe([&](const auto&) { ++calls; });
    selection.ApplyPick(9, Mode::Replace);
    selection.ApplyPick(9, Mode::Replace);
    selection.ApplyPick(4, Mode::Add);
    selection.ApplyPick(4, Mode::Add);
    selection.ApplyPick(7, Mode::Toggle);
    EXPECT_EQ(selection.GetAll(), (std::vector<SelectableId>{9, 4, 7}));
    EXPECT_EQ(calls, 3);
    selection.ApplyPick(9, Mode::Toggle);
    EXPECT_EQ(selection.GetPrimary(), 4U);
    selection.ApplyPick(4, Mode::Replace);
    EXPECT_EQ(selection.GetAll(), (std::vector<SelectableId>{4}));
    EXPECT_EQ(calls, 5);
    selection.Unsubscribe(subscription);
}

TEST(EditorSelectionManagerTest, ModifiedMissKeepsTheGroupAndPlainMissClearsIt)
{
    SagaEditor::SelectionManager selection;
    using Mode = SagaEditor::SelectionManager::PickMode;
    selection.SetSelection({7, 3});
    selection.ApplyPick(SagaEditor::kInvalidSelectableId, Mode::Toggle);
    selection.ApplyPick(SagaEditor::kInvalidSelectableId, Mode::Add);
    EXPECT_EQ(selection.GetAll(), (std::vector<SelectableId>{7, 3}));
    selection.ApplyPick(SagaEditor::kInvalidSelectableId, Mode::Replace);
    EXPECT_TRUE(selection.IsEmpty());
    selection.ApplyPick(SagaEditor::kInvalidSelectableId, Mode::Add);
    EXPECT_TRUE(selection.IsEmpty());
}

TEST(EditorSelectionManagerTest, SubscriptionCanBeDetachedBeforePanelDestruction)
{
    SagaEditor::SelectionManager manager;
    int calls = 0;
    const auto subscription = manager.Subscribe(
        [&calls](const auto&) { ++calls; });
    manager.SetSelection(42);
    manager.Unsubscribe(subscription);
    manager.SetSelection(43);
    EXPECT_EQ(calls, 1);
}

} // namespace
