// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/DebugDraw/DebugDrawBatch.h"
#include "RefCntAutoPtr.hpp"
#include "Buffer.h"
#include "DeviceContext.h"
#include "RenderDevice.h"
#include "PipelineState.h"
#include "Shader.h"
#include "ShaderResourceBinding.h"
#include "TextureView.h"

namespace SagaEngine::Render::Backend
{
struct DebugDrawPass
{
    DebugDraw::Batches batches;
    void DrawWorld(Diligent::IRenderDevice&, Diligent::IDeviceContext&,
                   Diligent::TEXTURE_FORMAT color, Diligent::TEXTURE_FORMAT depth,
                   Diligent::ITextureView* atlas);
    void DrawScreen(Diligent::IRenderDevice&, Diligent::IDeviceContext&,
                    Diligent::TEXTURE_FORMAT color, Diligent::TEXTURE_FORMAT depth,
                    Diligent::ITextureView* atlas);

private:
    enum class Mode { Tested, Hidden, Overlay };
    struct Pipeline
    {
        Diligent::TEXTURE_FORMAT color, depth;
        Mode mode;
        bool text;
        Diligent::RefCntAutoPtr<Diligent::IPipelineState> state;
        Diligent::RefCntAutoPtr<Diligent::IShaderResourceBinding> binding;
    };
    Diligent::RefCntAutoPtr<Diligent::IShader> vs, ps, glyphVS, glyphPS;
    Diligent::RefCntAutoPtr<Diligent::IBuffer> buffer;
    std::vector<Pipeline> pipelines;

    Pipeline* GetPipeline(Diligent::IRenderDevice&, Diligent::TEXTURE_FORMAT,
                          Diligent::TEXTURE_FORMAT, Mode, bool text);
    template<class V>
    void Draw(Diligent::IRenderDevice&, Diligent::IDeviceContext&, Diligent::TEXTURE_FORMAT,
              Diligent::TEXTURE_FORMAT, Mode, const std::vector<V>&, Diligent::ITextureView* atlas = nullptr);
};
} // namespace SagaEngine::Render::Backend
