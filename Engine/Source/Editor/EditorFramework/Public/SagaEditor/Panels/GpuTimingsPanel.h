// SPDX-License-Identifier: MPL-2.0
/// @file GpuTimingsPanel.h
/// @brief Panel that shows how long the GPU spends on each render pass.
///
/// Qt-free header. All widget internals live in the Impl (GpuTimingsPanel.cpp).

#pragma once

#include "SagaEditor/Panels/IPanel.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace SagaEditor
{

/// GPU time of one render pass.
struct GpuPassTime
{
    std::string name;
    double milliseconds = 0.0;
};

/// What the viewport's renderer measured, averaged over about half a second.
/// The numbers trail the screen by a few frames.
struct GpuTimingsSnapshot
{
    /// False when the renderer or the device cannot measure GPU time.
    bool supported = false;
    /// Frames in the average; 0 until the first measured frame comes back.
    std::uint32_t sampledFrames = 0;
    double frameMilliseconds = 0.0;
    /// Passes in the order they run.
    std::vector<GpuPassTime> passes;
};

// ─── GPU Timings Panel ───────────────────────────────────────────────────────

/// Lists GPU milliseconds per pass and for the whole frame. While visible it
/// asks its source for new numbers twice a second.
class GpuTimingsPanel final : public IPanel
{
public:
    using Source = std::function<GpuTimingsSnapshot()>;

    GpuTimingsPanel();
    ~GpuTimingsPanel() override;

    [[nodiscard]] PanelId GetPanelId() const override;
    [[nodiscard]] std::string GetTitle() const override;
    [[nodiscard]] QWidget* Widget() const noexcept override;

    void OnInit() override;
    void OnShutdown() override;

    /// Where the numbers come from, usually the world viewport. Without a
    /// source the panel says nothing is being measured.
    void SetSource(Source source);

    /// Reads the source now instead of waiting for the next tick.
    void Refresh();

    /// What the panel shows at the moment.
    [[nodiscard]] const GpuTimingsSnapshot& Shown() const noexcept;
    /// The line above the table, such as "Frame 4.20 ms over 30 frames".
    [[nodiscard]] std::string SummaryText() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace SagaEditor
