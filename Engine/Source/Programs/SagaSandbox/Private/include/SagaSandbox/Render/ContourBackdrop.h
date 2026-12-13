// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <SagaEngine/Render/Backend/RenderBackendFactory.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace SagaSandbox::Render
{
// Static terrain for the Sandbox preview. No ImGui dependency, hit targets or
// game widgets. Owns one coverage texture for both palettes and all resolutions.
class ContourBackdrop
{
    using Port = SagaEngine::Render::Backend::IRenderOverlaySubmission;
    using Frame = SagaEngine::Render::Backend::RenderOverlayFrame;
    static constexpr unsigned Width = 1600, Height = 1000;

    static float Elevation(float x, float y)
    {
        const float u = x + 0.24f * std::sin(2.7f * y + x) + 0.04f * std::sin(7.f * y);
        const float v = y + 0.16f * std::sin(3.6f * x - y) + 0.03f * std::cos(9.f * u);
        return 11.f * std::sin(1.6f * u + v) + 7.f * std::cos(2.1f * v - u)
             + 3.f * std::sin(3.1f * u + 2.f * v) + 0.4f * std::cos(8.f * v + u);
    }

public:
    explicit ContourBackdrop(Port& port) : port_(port)
    {
        // Derive screen-space distance to each contour on the source grid.
        std::vector<std::uint8_t> pixels(Width * Height * 4, 255);
        // Interpolate the smooth elevation field before rasterising fine lines.
        // This keeps trigonometry off the full-resolution inner loop.
        constexpr unsigned stride = 4, columns = Width / stride + 1;
        std::vector<float> samples(columns * (Height / stride + 1));
        for (unsigned y = 0; y <= Height / stride; ++y)
            for (unsigned x = 0; x < columns; ++x)
                samples[y * columns + x] = Elevation(x * stride * 0.0025f - 1.55f,
                                                       y * stride * 0.0025f - 1.25f);
        std::vector<float> previous(Width);
        for (unsigned y = 0; y < Height; ++y)
        {
            const float ty = static_cast<float>(y % stride) / stride;
            const float* row = samples.data() + (y / stride) * columns;
            float left = 0.f;
            for (unsigned x = 0; x < Width; ++x)
            {
                const float tx = static_cast<float>(x % stride) / stride;
                const float* cell = row + x / stride;
                const float z = std::lerp(std::lerp(cell[0], cell[1], tx),
                    std::lerp(cell[columns], cell[columns + 1], tx), ty);
                const float dx = x ? z - left : 0.f;
                const float dy = y ? z - previous[x] : 0.f;
                previous[x] = left = z;
                const float level = std::round(z);
                const float distance = std::abs(z - level) /
                    (std::max)(0.001f, std::sqrt(dx * dx + dy * dy));
                const bool major = static_cast<int>(level) % 5 == 0;
                const float coverage = std::clamp((major ? 1.55f : 1.1f) - distance, 0.f, 1.f);
                pixels[(y * Width + x) * 4 + 3] =
                    static_cast<std::uint8_t>(coverage * (major ? 110.f : 64.f));
            }
        }
        // Reserve a solid texel for the paper under the transparent ink.
        pixels[3] = 255;
        texture_ = port_.CreateOverlayTextureResource({Width, Height, Width * 4}, pixels.data());
        if (!texture_) return;
        auto& list = frame_.drawLists.emplace_back();
        list.vertices.resize(8);
        list.indices = {0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7};
        auto& cmd = list.commands.emplace_back();
        cmd.texture = texture_;
        cmd.elementCount = 12;
    }

    ~ContourBackdrop()
    {
        if (texture_) port_.DestroyOverlayTextureResource(texture_);
    }
    ContourBackdrop(const ContourBackdrop&) = delete;
    ContourBackdrop& operator=(const ContourBackdrop&) = delete;

    bool Draw(float width, float height, bool dark)
    {
        if (!texture_ || width <= 0 || height <= 0) return false;
        frame_.displaySize[0] = width;
        frame_.displaySize[1] = height;
        auto& list = frame_.drawLists.front();
        list.commands.front().clipRect = {0, 0, width, height};
        const float scale = (std::max)(width / Width, height / Height);
        const float du = width / (2.f * scale * Width);
        const float dv = height / (2.f * scale * Height);
        for (int i = 0; i < 4; ++i)
        {
            const bool right = i == 1 || i == 2, bottom = i >= 2;
            const float x = right ? width : 0, y = bottom ? height : 0;
            list.vertices[i] = {{x, y}, {0.5f / Width, 0.5f / Height},
                                dark ? 0xff191715u : 0xffebeeefu};
            list.vertices[i + 4] = {{x, y}, {0.5f + (right ? du : -du), 0.5f + (bottom ? dv : -dv)},
                                    dark ? 0xff716356u : 0xff89948au};
        }
        return port_.SubmitOverlayFrame(frame_).Succeeded();
    }

private:
    Port& port_;
    Frame frame_;
    SagaEngine::Render::Backend::RenderOverlayTextureHandle texture_{};
};
} // namespace SagaSandbox::Render
