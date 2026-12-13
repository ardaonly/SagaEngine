// SPDX-License-Identifier: MPL-2.0
/// @file DiligentConstantUploadRing.h
/// @brief GPU memory for the inline constants of each frame.

#pragma once

#include "Buffer.h"
#include "RefCntAutoPtr.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace Diligent
{
struct IDeviceContext;
struct IRenderDevice;
} // namespace Diligent

namespace SagaEngine::Graphics::Backends::Diligent::Runtime
{

/// Where one SetConstants call's bytes sit in the frame's GPU memory.
struct ConstantSlice
{
    std::uint32_t chunk = 0;
    std::uint32_t byteOffset = 0;
    std::uint32_t byteSize = 0;

    [[nodiscard]] bool IsValid() const noexcept
    {
        return byteSize != 0u;
    }
};

struct ConstantUploadDiagnostics
{
    std::uint64_t frameBytes = 0;
    std::uint64_t peakFrameBytes = 0;
    std::uint64_t uploadedBytes = 0;
    /// Times a frame moved on to another chunk because the current one was
    /// full. Steady growth means kChunkBytes is too small for the scene.
    std::uint32_t secondaryChunkCount = 0;
    std::uint32_t overflowCount = 0;
    std::uint32_t bufferCreateFailures = 0;
};

/// Each frame slot owns a list of uniform buffers of kChunkBytes. A frame
/// starts in its slot's first chunk and opens the next one when a slice does
/// not fit; past kMaxChunks the slice is refused. A slot's buffers are reused
/// only after the frame slot tracker has waited for that slot, so a frame never
/// writes memory that an earlier frame's draws still read. Allocate only copies
/// into CPU staging; Upload creates missing buffers and copies new bytes to
/// the GPU before the draws that read them are recorded.
class DiligentConstantUploadRing final
{
public:
    static constexpr std::uint64_t kChunkBytes = 1024ull * 1024ull;
    static constexpr std::uint32_t kMaxChunks = 16u;

    struct Mark
    {
        std::uint32_t chunk = 0;
        std::uint64_t cursor = 0;
        std::uint64_t frameBytes = 0;
    };

    DiligentConstantUploadRing() = default;
    ~DiligentConstantUploadRing();

    DiligentConstantUploadRing(const DiligentConstantUploadRing&) = delete;
    DiligentConstantUploadRing& operator=(const DiligentConstantUploadRing&) =
        delete;

    /// Drops every buffer. The caller has waited for the GPU.
    void Configure(std::uint32_t frameSlotCount, std::uint64_t alignment);
    void Release() noexcept;
    void BeginFrame(std::uint32_t frameSlot);

    [[nodiscard]] ConstantSlice Allocate(std::span<const std::byte> bytes);
    [[nodiscard]] Mark Position() const noexcept;
    /// Forgets every slice allocated since @p mark that is not uploaded yet.
    void Rewind(Mark mark) noexcept;
    [[nodiscard]] bool Upload(
        ::Diligent::IRenderDevice& device,
        ::Diligent::IDeviceContext& context);
    [[nodiscard]] ::Diligent::IBuffer* Buffer(std::uint32_t chunk) const noexcept;

    [[nodiscard]] std::uint64_t Alignment() const noexcept;
    [[nodiscard]] ConstantUploadDiagnostics Diagnostics() const noexcept;

private:
    struct Chunk
    {
        std::vector<std::byte> staging;
        std::uint64_t cursor = 0;
        std::uint64_t uploaded = 0;
        ::Diligent::RefCntAutoPtr<::Diligent::IBuffer> buffer;
    };

    [[nodiscard]] std::vector<Chunk>& ActiveChunks();
    [[nodiscard]] const std::vector<Chunk>* ActiveChunksIfAny() const noexcept;

    std::vector<std::vector<Chunk>> m_slots;
    std::uint32_t m_activeSlot = 0;
    std::uint32_t m_activeChunk = 0;
    std::uint64_t m_alignment = 256;
    ConstantUploadDiagnostics m_diagnostics{};
};

} // namespace SagaEngine::Graphics::Backends::Diligent::Runtime
