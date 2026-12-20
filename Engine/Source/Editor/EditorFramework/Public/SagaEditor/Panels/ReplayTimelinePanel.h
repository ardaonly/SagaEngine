// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEditor/Panels/IPanel.h"

#include <cstdint>
#include <filesystem>
#include <memory>

namespace SagaEditor
{
// A read-only preview. It owns no scene document or live runtime connections.
class ReplayTimelinePanel : public IPanel
{
public:
    // EditorQt implements the panel; nothing here depends on Qt.
    [[nodiscard]] static std::unique_ptr<ReplayTimelinePanel> Create();

    // Only trusted recordings from a compatible build. Failure keeps the old timeline.
    [[nodiscard]] virtual bool OpenRecording(const std::filesystem::path& path) = 0;

    // The supplied ticks represent the same instant on the two local clocks.
    [[nodiscard]] virtual bool CompareRecording(const std::filesystem::path& other,
                                                std::uint32_t currentTick, std::uint32_t otherTick,
                                                double tolerance = 0.0001) = 0;

    // Export uses the last successful comparison. Checking requires a client recording.
    [[nodiscard]] virtual bool SaveTest(const std::filesystem::path& path,
                                        bool currentTickOnly = false) = 0;
    [[nodiscard]] virtual bool CheckTest(const std::filesystem::path& path) = 0;
};
} // namespace SagaEditor
