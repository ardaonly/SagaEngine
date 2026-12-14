// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/DebugDraw/DebugDrawBatch.h"
#include "RefCntAutoPtr.hpp"
#include "Buffer.h"
#include "DeviceContext.h"
#include "RenderDevice.h"
#include "PipelineState.h"
#include "Shader.h"

namespace SagaEngine::Render::Backend
{
struct DebugDrawPass
{
    DebugDraw::Batches batches;
    void DrawWorld(Diligent::IRenderDevice&, Diligent::IDeviceContext&,
                   Diligent::TEXTURE_FORMAT color, Diligent::TEXTURE_FORMAT depth);
    void DrawScreen(Diligent::IRenderDevice&, Diligent::IDeviceContext&,
                    Diligent::TEXTURE_FORMAT color, Diligent::TEXTURE_FORMAT depth);

private:
    enum class Mode { Tested, Hidden, Overlay };
    struct Pipeline
    {
        Diligent::TEXTURE_FORMAT color, depth;
        Mode mode;
        Diligent::RefCntAutoPtr<Diligent::IPipelineState> state;
    };
    Diligent::RefCntAutoPtr<Diligent::IShader> vs, ps;
    Diligent::RefCntAutoPtr<Diligent::IBuffer> buffer;
    std::vector<Pipeline> pipelines;

    Diligent::IPipelineState* GetPipeline(Diligent::IRenderDevice&, Diligent::TEXTURE_FORMAT,
                                          Diligent::TEXTURE_FORMAT, Mode);
    void Draw(Diligent::IRenderDevice&, Diligent::IDeviceContext&, Diligent::TEXTURE_FORMAT,
              Diligent::TEXTURE_FORMAT, Mode, const DebugDraw::Vertices&);
};
} // namespace SagaEngine::Render::Backend
