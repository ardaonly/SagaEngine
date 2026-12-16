// SPDX-License-Identifier: MPL-2.0
/// @file DiligentGpuScopeTimer.h
/// @brief Private GPU timestamps around frames and timing scopes.

#pragma once

#include "SagaEngine/Graphics/Backend/GraphicsBackend.h"

#include <memory>
#include <string_view>

namespace Diligent
{
struct IDeviceContext;
struct IRenderDevice;
} // namespace Diligent

namespace SagaEngine::Graphics::Backends::Diligent::Runtime
{

/// Writes a GPU timestamp at each frame's start and end and around each
/// timing scope, reads them back once the GPU is done with the frame, and
/// keeps the averaged report. It never waits for the GPU: a frame whose
/// timestamps are not ready yet is read on a later frame, and when every
/// record is still in flight the new frame simply goes unmeasured.
///
/// Finished scopes also go to the profiler's GPU row when Saga is built with
/// Tracy.
class DiligentGpuScopeTimer final
{
public:
    DiligentGpuScopeTimer();
    ~DiligentGpuScopeTimer();
    DiligentGpuScopeTimer(const DiligentGpuScopeTimer&) = delete;
    DiligentGpuScopeTimer& operator=(const DiligentGpuScopeTimer&) = delete;

    /// Returns whether the device writes timestamps. Without them every
    /// other call does nothing and the report says unsupported.
    bool Initialize(::Diligent::IRenderDevice* device, ::Diligent::IDeviceContext* context);
    void Shutdown() noexcept;

    void BeginFrame();
    void EndFrame();

    /// Ignored outside a frame and while another scope is open.
    void BeginScope(std::string_view name);
    void EndScope();

    [[nodiscard]] bool IsSupported() const noexcept;
    [[nodiscard]] GraphicsGpuTimingReport Report() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_Impl;
};

} // namespace SagaEngine::Graphics::Backends::Diligent::Runtime
