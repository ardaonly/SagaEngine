// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEditor/Panels/IPanel.h"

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

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace SagaEditor
