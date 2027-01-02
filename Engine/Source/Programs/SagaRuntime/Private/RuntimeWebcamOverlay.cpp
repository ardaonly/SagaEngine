// SPDX-License-Identifier: MPL-2.0
#include "RuntimeWebcam.h"

#include <algorithm>
#include <array>
#include <utility>

namespace SagaRuntimeApp
{
namespace
{
namespace Draw = SagaEngine::Render::Backend;

// A camera and its stop key, drawn last, outside the script-controlled UI.
Draw::RenderOverlayTextureHandle Indicator(WebcamOverlay::Output& output)
{
    constexpr const char* rows[] = {
        "......................",
        "......................",
        "..++++++..+..###.###..",
        "..++++++.++..#...#.#..",
        "..+++++++++..###.###..",
        "..++++++.++..#.....#..",
        "..++++++..+..#...###..",
        "......................",
        "......................"
    };
    std::array<std::uint8_t, 22 * 9 * 4> pixels{};
    auto* p = pixels.data();
    for (const char* row : rows)
        for (int x = 0; x < 22; ++x)
        {
            const char c = row[x];
            *p++ = c == '.' ? 12 : c == '+' ? 72 : 255;
            *p++ = c == '.' ? 24 : 255;
            *p++ = c == '.' ? 28 : c == '+' ? 160 : 255;
            *p++ = 255;
        }
    return output.CreateOverlayTextureResource({22, 9, 88}, pixels.data());
}

void Quad(Draw::RenderOverlayFrame& frame, Draw::RenderOverlayTextureHandle texture,
          float x, float y, float w, float h, bool mirrored)
{
    auto& list = frame.drawLists.emplace_back();
    const float u = mirrored ? 1.f : 0.f;
    list.vertices = {{{x, y}, {u, 0}}, {{x + w, y}, {1 - u, 0}},
                     {{x + w, y + h}, {1 - u, 1}}, {{x, y + h}, {u, 1}}};
    list.indices = {0, 1, 2, 0, 2, 3};
    list.commands.push_back({texture, {0, 0, frame.displaySize[0], frame.displaySize[1]}, 0, 0, 6});
}
} // namespace

void WebcamOverlay::Release(Output& output)
{
    if (preview_) output.DestroyOverlayTextureResource(std::exchange(preview_, {}));
    if (indicator_) output.DestroyOverlayTextureResource(std::exchange(indicator_, {}));
}

bool WebcamOverlay::Submit(Output& output, const RuntimeWebcam& webcam, float width, float height)
{
    if (!webcam.Active())
    {
        Release(output);
        return true;
    }
    if (!indicator_)
    {
        if (!output.InitializeOverlay().Succeeded()) return false;
        indicator_ = Indicator(output);
        if (!indicator_) return false;
    }
    Draw::RenderOverlayFrame frame;
    frame.displaySize[0] = width;
    frame.displaySize[1] = height;
    const bool show = webcam.visible_ && webcam.ready_;
    if (preview_ && (!show || serial_ != webcam.serial_))
        output.DestroyOverlayTextureResource(std::exchange(preview_, {}));
    if (show)
    {
        const auto& image = webcam.frame_;
        if (!preview_)
        {
            preview_ = output.CreateOverlayTextureResource(
                {image.width, image.height, image.width * 4}, image.rgba.data());
            if (!preview_) return false;
            serial_ = webcam.serial_;
        }
        const float ratio = static_cast<float>(image.width) / image.height;
        const float w = std::min(width * webcam.width_ / 100, height * ratio);
        const float h = w / ratio;
        Quad(frame, preview_, std::min(width * webcam.x_ / 100, width - w),
             std::min(height * webcam.y_ / 100, height - h), w, h, webcam.mirrored_);
    }
    const float scale = std::clamp(height / 360.f, 2.f, 5.f);
    Quad(frame, indicator_, 6, 6, 22 * scale, 9 * scale, false);
    return output.SubmitOverlayFrame(frame).Succeeded();
}
} // namespace SagaRuntimeApp
