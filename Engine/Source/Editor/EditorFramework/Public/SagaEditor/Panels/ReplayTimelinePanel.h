// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEditor/Panels/IPanel.h"

#include <cstdint>
#include <filesystem>
#include <memory>

namespace SagaEditor
{
// A read-only preview. It owns no scene document or live runtime connections.
class ReplayTimelinePanel final : public IPanel
{
public:
    ReplayTimelinePanel();
    ~ReplayTimelinePanel() override;

    [[nodiscard]] PanelId GetPanelId() const override;
    [[nodiscard]] std::string GetTitle() const override;
    [[nodiscard]] QWidget* Widget() const noexcept override;
    void OnShutdown() override;

    // Only trusted recordings from a compatible build. Failure keeps the old timeline.
    [[nodiscard]] bool OpenRecording(const std::filesystem::path& path);

    // The supplied ticks represent the same instant on the two local clocks.
    [[nodiscard]] bool CompareRecording(const std::filesystem::path& other, std::uint32_t currentTick,
                                        std::uint32_t otherTick, double tolerance = 0.0001);

    // Export uses the last successful comparison. Checking requires a client recording.
    [[nodiscard]] bool SaveTest(const std::filesystem::path& path, bool currentTickOnly = false);
    [[nodiscard]] bool CheckTest(const std::filesystem::path& path);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace SagaEditor
