// SPDX-License-Identifier: MPL-2.0
/// @file DiligentPipelineResourceLayout.h
/// @brief Shader variable types of a Saga pipeline's Diligent resource layout.

#pragma once

#include "SagaEngine/Graphics/Bindings/GraphicsBindingTypes.h"

#include "PipelineState.h"

#include <string>
#include <vector>

namespace SagaEngine::Render::Backend
{

/// Storage behind a PipelineResourceLayoutDesc. The desc points into it, so it
/// must outlive pipeline creation.
struct DiligentPipelineResourceLayout
{
    std::vector<std::string> names;
    std::vector<Diligent::ShaderResourceVariableDesc> variables;
};

/// Fills @p out for a pipeline that uses @p bindings. Set resources are mutable
/// by default. Inline constants are rebound to a new range before most draws,
/// so their variables are dynamic: Diligent gives every commit fresh
/// descriptors and a draw never rewrites descriptors that an earlier draw
/// still reads.
[[nodiscard]] inline DiligentPipelineResourceLayout BuildPipelineResourceLayout(
    const ::SagaEngine::Graphics::GraphicsBindingLayoutDesc& bindings,
    Diligent::PipelineResourceLayoutDesc& out)
{
    namespace Gfx = ::SagaEngine::Graphics;
    DiligentPipelineResourceLayout result;
    std::vector<Diligent::SHADER_TYPE> stages;
    for (const auto& slot : bindings.slots)
    {
        if (slot.type != Gfx::GraphicsBindingType::InlineConstants)
        {
            continue;
        }
        auto stage = Diligent::SHADER_TYPE_UNKNOWN;
        if ((slot.stages & Gfx::kGraphicsShaderStageVertex) != 0u)
        {
            stage |= Diligent::SHADER_TYPE_VERTEX;
        }
        if ((slot.stages & Gfx::kGraphicsShaderStageFragment) != 0u)
        {
            stage |= Diligent::SHADER_TYPE_PIXEL;
        }
        if ((slot.stages & Gfx::kGraphicsShaderStageCompute) != 0u)
        {
            stage |= Diligent::SHADER_TYPE_COMPUTE;
        }
        result.names.push_back(Gfx::GraphicsInlineConstantsName(slot.slot));
        stages.push_back(stage);
    }
    // Names are complete before any desc takes a pointer into them.
    for (std::size_t i = 0; i < result.names.size(); ++i)
    {
        result.variables.emplace_back(
            stages[i],
            result.names[i].c_str(),
            Diligent::SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC);
    }
    out.DefaultVariableType = Diligent::SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE;
    out.Variables = result.variables.data();
    out.NumVariables = static_cast<Diligent::Uint32>(result.variables.size());
    return result;
}

} // namespace SagaEngine::Render::Backend
