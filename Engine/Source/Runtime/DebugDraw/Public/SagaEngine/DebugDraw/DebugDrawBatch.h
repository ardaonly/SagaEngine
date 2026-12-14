// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/DebugDraw/DebugDraw.h"
#include "SagaEngine/Math/Mat4.h"

namespace SagaEngine::DebugDraw
{
/// Clip-space position and straight-alpha colour for the renderer.
struct Vertex
{
    float x, y, z, w;
    Color color;
};
using Vertices = std::vector<Vertex>;

// Independent of the GPU API. Reuse the buffers across frames and cameras.
struct Batches
{
    Vertices tested, hidden, overlay, screen;
    std::size_t dropped{};
    void Build(const Frame& frame, const Math::Mat4& vp,
               std::uint32_t width, std::uint32_t height);
};
} // namespace SagaEngine::DebugDraw
