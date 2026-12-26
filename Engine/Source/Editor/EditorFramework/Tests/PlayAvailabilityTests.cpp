// SPDX-License-Identifier: MPL-2.0
#include "SagaEditor/Shell/PlayAvailability.h"

#include <gtest/gtest.h>

using SagaEditor::PlayAvailabilityFor;
using SagaEditor::RuntimePlayState;

TEST(PlayAvailabilityTests, WithAProjectOpenPlayCanAlwaysBePressed)
{
    // Every state but Stopping: a finished, failed or running game included,
    // since Play is also the Stop button.
    for (const auto state : {RuntimePlayState::Idle, RuntimePlayState::Preparing, RuntimePlayState::Starting,
                             RuntimePlayState::Running, RuntimePlayState::Completed, RuntimePlayState::Failed})
    {
        const auto availability = PlayAvailabilityFor(true, state);
        EXPECT_TRUE(availability.enabled) << static_cast<int>(state);
        EXPECT_TRUE(availability.reason.empty());
    }
}

TEST(PlayAvailabilityTests, AGreyPlaySaysWhy)
{
    const auto closed = PlayAvailabilityFor(false, RuntimePlayState::Idle);
    EXPECT_FALSE(closed.enabled);
    EXPECT_FALSE(closed.reason.empty());
    const auto stopping = PlayAvailabilityFor(true, RuntimePlayState::Stopping);
    EXPECT_FALSE(stopping.enabled);
    EXPECT_FALSE(stopping.reason.empty());
}
