// SPDX-License-Identifier: MPL-2.0
/// @file DiligentNativeResourceOwner.cpp
/// @brief Private Saga-owned Diligent resource factory and quarantine owner.

#include "SagaEngine/Render/Backend/Diligent/DiligentNativeResourceOwner.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentNativeResourceOwnerImpl.h"

#include "SagaEngine/Render/Backend/Diligent/DiligentNativeTextureFactory.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentPipelineResourceLayout.h"

#include "RefCntAutoPtr.hpp"
#include "RenderDevice.h"
#include "Buffer.h"
#include "Texture.h"
#include "Sampler.h"
#include "Shader.h"
#include "PipelineState.h"

#include <algorithm>
#include <cstring>
#include <limits>
#include <vector>
namespace SagaEngine::Render::Backend
{
using namespace DiligentNativeResourceDetail;

namespace Gfx = ::SagaEngine::Graphics;

namespace
{

constexpr std::uint64_t kMaxB3NativeBufferBytes =
    256ull * 1024ull * 1024ull;

} // namespace

DiligentNativeResourceOwner::DiligentNativeResourceOwner()
    : m_Impl(std::make_unique<Impl>())
{
}

DiligentNativeResourceOwner::~DiligentNativeResourceOwner() = default;

void DiligentNativeResourceOwner::Bind(
    DiligentDeviceServices services) noexcept
{
    m_Impl->services = services;
}

void DiligentNativeResourceOwner::ReleaseAll() noexcept
{
    m_Impl->pipelines.clear();
    m_Impl->shaders.clear();
    m_Impl->samplers.clear();
    m_Impl->textures.clear();
    m_Impl->buffers.clear();
    m_Impl->services = {};
}

bool DiligentNativeResourceOwner::CanCreateNative() const noexcept
{
    return m_Impl->services.IsBound();
}

bool DiligentNativeResourceOwner::IsBufferUsageSupported(
    Gfx::BufferUsage usage) noexcept
{
    return ToBindFlags(usage) != Diligent::BIND_NONE;
}

bool DiligentNativeResourceOwner::IsBufferSizeSupported(
    std::uint64_t sizeBytes) noexcept
{
    return sizeBytes != 0u &&
           sizeBytes <=
               static_cast<std::uint64_t>(
                   std::numeric_limits<std::size_t>::max()) &&
           sizeBytes <= kMaxB3NativeBufferBytes;
}

DiligentNativeResourceToken DiligentNativeResourceOwner::AllocateToken(
    DiligentNativeResourceKind kind) noexcept
{
    return m_Impl->AllocateToken(kind);
}

} // namespace SagaEngine::Render::Backend
