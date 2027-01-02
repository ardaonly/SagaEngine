// SPDX-License-Identifier: MPL-2.0
/// @file DiligentGraphicsRuntime.h
/// @brief Private Diligent runtime frame and upload vocabulary.

#pragma once

#include "SagaEngine/Graphics/Backends/Diligent/Runtime/DiligentConstantUploadRing.h"
#include "SagaEngine/Graphics/Handles/GraphicsHandle.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentDeviceServices.h"
#include "SagaEngine/Render/Backend/RenderBackendFactory.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace SagaEngine::Graphics::Backends::Diligent
{
class DiligentBindingCache;
class DiligentFallbackResources;
struct DiligentBindingCacheResolveResult;
struct DiligentNativeBindingDiagnostics;
struct DiligentResolvedBindingSet;

} // namespace SagaEngine::Graphics::Backends::Diligent

namespace Diligent
{
struct IBuffer;
struct IDeviceContext;
struct IPipelineState;
struct IRenderDevice;
struct IShader;
struct IShaderResourceBinding;
struct IShaderResourceVariable;
struct ISwapChain;
} // namespace Diligent

namespace SagaEngine::Render::Backend
{
class DiligentFrameSlotTracker;
class DiligentGpuTimeline;
class DiligentNativeResourceOwner;
} // namespace SagaEngine::Render::Backend

namespace SagaEngine::Graphics::Backends::Diligent::Runtime
{

class DiligentGpuScopeTimer;

namespace RenderBackend = ::SagaEngine::Render::Backend;

struct FrameToken
{
    std::uint64_t frameIndex = 0;
    std::uint32_t frameSlot = 0;
    std::uint32_t frameSlotGeneration = 0;
    std::uint64_t submissionSerial = 0;
    std::uint64_t completedSerial = 0;

    [[nodiscard]] bool IsValid() const noexcept
    {
        return submissionSerial != 0u;
    }
};

struct NativeShaderBindingHandle
{
    std::uint32_t index = 0;
    std::uint32_t generation = 0;

    [[nodiscard]] bool IsValid() const noexcept
    {
        return index != 0u && generation != 0u;
    }
};

struct NativeShaderBindingView
{
    ::Diligent::IShaderResourceBinding* srb = nullptr;
    ::Diligent::IShaderResourceVariable* albedoVariable = nullptr;
    ::Diligent::IShaderResourceVariable* shadowVariable = nullptr;

    [[nodiscard]] bool IsValid() const noexcept
    {
        return srb != nullptr;
    }
};

struct NativeOverlayBindingView
{
    ::Diligent::IShaderResourceBinding* srb = nullptr;
    ::Diligent::IShaderResourceVariable* textureVariable = nullptr;

    [[nodiscard]] bool IsValid() const noexcept
    {
        return srb != nullptr && textureVariable != nullptr;
    }
};

struct GraphicsFrameContext
{
    FrameToken token{};
    DiligentConstantUploadRing* constants = nullptr;
};

class DiligentGraphicsRuntime final
{
public:
    explicit DiligentGraphicsRuntime(std::uint32_t frameSlotCount = 3);
    ~DiligentGraphicsRuntime();

    DiligentGraphicsRuntime(const DiligentGraphicsRuntime&) = delete;
    DiligentGraphicsRuntime& operator=(const DiligentGraphicsRuntime&) =
        delete;
    DiligentGraphicsRuntime(DiligentGraphicsRuntime&&) = delete;
    DiligentGraphicsRuntime& operator=(DiligentGraphicsRuntime&&) = delete;

    [[nodiscard]] bool Initialize(
        const RenderBackend::RenderBackendConfig& config,
        const RenderBackend::SwapchainDesc& swapchain,
        const DiligentGraphicsRuntime* owner = nullptr);
    void Shutdown();
    void Resize(std::uint32_t width, std::uint32_t height);
    /// Takes effect when the next frame is presented.
    void SetVSync(bool vsync) noexcept;
    void PresentActiveFrame();

    [[nodiscard]] GraphicsFrameContext BeginFrame(
        std::uint64_t completedSerial);
    [[nodiscard]] std::uint64_t DeferredReleaseSerial() const noexcept;
    void RetireCompleted(std::uint64_t completedSerial) noexcept;

    [[nodiscard]] const FrameToken& LastFrameToken() const noexcept;
    [[nodiscard]] RenderBackend::RenderBackendStatus Status() const noexcept;
    [[nodiscard]] bool IsInitialized() const noexcept;
    [[nodiscard]] ::Diligent::IRenderDevice* Device() const noexcept;
    [[nodiscard]] ::Diligent::IDeviceContext* Context() const noexcept;
    [[nodiscard]] ::Diligent::ISwapChain* SwapChain() const noexcept;
    [[nodiscard]] RenderBackend::DiligentDeviceServices Services()
        const noexcept;
    [[nodiscard]] RenderBackend::DiligentNativeResourceOwner&
    NativeResources() noexcept;
    [[nodiscard]] const RenderBackend::DiligentNativeResourceOwner&
    NativeResources() const noexcept;
    [[nodiscard]] RenderBackend::DiligentGpuTimeline& Timeline() noexcept;
    [[nodiscard]] const RenderBackend::DiligentGpuTimeline& Timeline()
        const noexcept;
    [[nodiscard]] RenderBackend::DiligentFrameSlotTracker& FrameSlots()
        noexcept;
    [[nodiscard]] const RenderBackend::DiligentFrameSlotTracker& FrameSlots()
        const noexcept;
    /// GPU timestamps around frames and timing scopes.
    [[nodiscard]] DiligentGpuScopeTimer& GpuScopeTimer() noexcept;
    [[nodiscard]] const DiligentGpuScopeTimer& GpuScopeTimer() const noexcept;
    [[nodiscard]] DiligentBindingCache& BindingCache() noexcept;
    [[nodiscard]] const DiligentBindingCache& BindingCache() const noexcept;
    [[nodiscard]] DiligentFallbackResources& FallbackResources() noexcept;
    [[nodiscard]] const DiligentFallbackResources& FallbackResources()
        const noexcept;
    [[nodiscard]] NativeShaderBindingHandle CreateMaterialBinding(
        ::Diligent::IPipelineState& pipeline);
    [[nodiscard]] NativeShaderBindingHandle CreateOverlayBinding(
        ::Diligent::IPipelineState& pipeline);
    void DestroyMaterialBinding(NativeShaderBindingHandle handle) noexcept;
    [[nodiscard]] NativeShaderBindingView ResolveMaterialBinding(
        NativeShaderBindingHandle handle) noexcept;
    [[nodiscard]] NativeOverlayBindingView ResolveOverlayBinding(
        NativeShaderBindingHandle handle) noexcept;
    void ReleaseMaterialBindings() noexcept;

    [[nodiscard]] std::uint32_t FrameSlotCount() const noexcept;
    [[nodiscard]] DiligentConstantUploadRing& Constants() noexcept;
    [[nodiscard]] const DiligentConstantUploadRing& Constants() const noexcept;

    /// Next creation serial for a graphics resource. Every graphics adapter on
    /// this runtime takes its serials here, so the binding cache the adapters
    /// share never mixes up two resources that got the same handle.
    [[nodiscard]] std::uint64_t AllocateResourceCreationSerial() noexcept
    {
        return m_nextResourceCreationSerial++;
    }

private:
    struct NativeState;
    std::unique_ptr<NativeState> m_native;
    std::vector<std::uint32_t> m_slotGenerations;
    FrameToken m_lastToken{};
    DiligentConstantUploadRing m_constants;
    std::uint64_t m_nextResourceCreationSerial = 1;
};

} // namespace SagaEngine::Graphics::Backends::Diligent::Runtime
