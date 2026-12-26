// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEditor/Play/RuntimeProcessController.h"

#include <string>

namespace SagaEditor
{
/// Whether Play and Check Game can be pressed, and the one line the button
/// shows when they can't. This is the only rule that greys them out: with a
/// project open they can always be pressed, and whatever else stands in the
/// way (packages to refresh, a check still running, unsaved edits) is dealt
/// with when they are pressed, or said in a note.
struct PlayAvailability
{
    bool enabled = false;
    std::string reason;
};

[[nodiscard]] inline PlayAvailability PlayAvailabilityFor(const bool projectOpen, const RuntimePlayState state)
{
    if (!projectOpen) return {false, "Open or create a project to play it."};
    if (state == RuntimePlayState::Stopping) return {false, "The game is stopping."};
    return {true, {}};
}
} // namespace SagaEditor
