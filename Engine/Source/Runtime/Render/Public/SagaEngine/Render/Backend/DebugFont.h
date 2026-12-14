// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/DebugDraw/DebugDrawBatch.h"
#include "SagaEngine/Render/Backend/RenderBackendFactory.h"

namespace SagaEngine::Render::Backend
{
// The host owns the overlay texture. A stale handle simply suppresses text.
struct DebugFont
{
    DebugDraw::Font metrics;
    RenderOverlayTextureHandle atlas{};
};
} // namespace SagaEngine::Render::Backend
