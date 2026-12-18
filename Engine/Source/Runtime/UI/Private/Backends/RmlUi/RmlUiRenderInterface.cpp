// SPDX-License-Identifier: MPL-2.0
/// @file RmlUiRenderInterface.cpp

#include "RmlUiRenderInterface.h"
#include "SagaEngine/Resources/Formats/TextureImporter.h"

#include <cstdio>

#include <algorithm>
#include <cstdint>

namespace SagaEngine::UI::Backends
{
namespace SagaRender = ::SagaEngine::Render::Backend;

void RmlUiRenderInterface::Configure(SagaRender::IRenderOverlaySubmission* submission,
    UiViewport viewport, Rml::FileInterface* files, std::vector<UiDiagnostic>* diagnostics) noexcept
{
    files_ = files;
    diagnostics_ = diagnostics;
    submission_ = submission;
    viewport_ = viewport;
}

bool RmlUiRenderInterface::Initialize()
{
    if (initialized_) return true;
    if (submission_)
    {
        const auto result = submission_->InitializeOverlay();
        if (!result.Succeeded()) return false;
        const std::uint8_t white[] = {255U, 255U, 255U, 255U};
        SagaRender::RenderOverlayTextureDesc desc;
        desc.width = 1;
        desc.height = 1;
        desc.rowPitchBytes = 4;
        fallbackTexture_ = submission_->CreateOverlayTextureResource(desc, white);
        if (!fallbackTexture_)
        {
            submission_->ShutdownOverlay();
            return false;
        }
    }
    initialized_ = true;
    return true;
}

void RmlUiRenderInterface::Shutdown() noexcept
{
    if (!initialized_ && textures_.empty() && geometry_.empty()) return;
    recording_ = false;
    ReleaseRetiredTextures();
    if (submission_ && initialized_)
    {
        for (const auto& [_, texture] : textures_)
            submission_->DestroyOverlayTextureResource(texture);
        if (fallbackTexture_) submission_->DestroyOverlayTextureResource(fallbackTexture_);
        submission_->ShutdownOverlay();
    }
    textures_.clear();
    geometry_.clear();
    frame_ = {};
    scissorEnabled_ = false;
    fallbackTexture_ = {};
    initialized_ = false;
    nextGeometryHandle_ = 1;
    nextTextureHandle_ = 1;
}

void RmlUiRenderInterface::SetViewport(UiViewport viewport) noexcept
{
    viewport_ = viewport;
}

void RmlUiRenderInterface::ReleaseRetiredTextures() noexcept
{
    for (const auto handle : retiredTextures_)
        submission_->DestroyOverlayTextureResource(handle);
    retiredTextures_.clear();
}

void RmlUiRenderInterface::BeginFrame()
{
    ReleaseRetiredTextures();
    recording_ = true;
    frame_ = {};
    frame_.displaySize[0] = static_cast<float>(viewport_.width);
    frame_.displaySize[1] = static_cast<float>(viewport_.height);
    // Rml already produced vertices and clip rectangles in physical pixels.
    frame_.framebufferScale[0] = frame_.framebufferScale[1] = 1.0f;
}

bool RmlUiRenderInterface::EndFrame(UiRenderStats& stats)
{
    stats.drawCallCount = frame_.drawLists.size();
    stats.compiledGeometryCount = geometry_.size();
    stats.textureCount = textures_.size();
    const bool accepted = viewport_.width == 0 || viewport_.height == 0 ||
        !submission_ || submission_->SubmitOverlayFrame(frame_).Succeeded();
    recording_ = false;
    ReleaseRetiredTextures();
    return accepted;
}

void RmlUiRenderInterface::RenderGeometry(Rml::Vertex* vertices, int numVertices,
    int* indices, int numIndices, Rml::TextureHandle texture,
    const Rml::Vector2f& translation)
{
    Append(vertices, numVertices, indices, numIndices, texture, translation);
}

Rml::CompiledGeometryHandle RmlUiRenderInterface::CompileGeometry(Rml::Vertex* vertices,
    int numVertices, int* indices, int numIndices, Rml::TextureHandle texture)
{
    if (!vertices || !indices || numVertices <= 0 || numIndices <= 0) return 0;
    const auto handle = nextGeometryHandle_++;
    geometry_.emplace(handle, Geometry{
        std::vector<Rml::Vertex>(vertices, vertices + numVertices),
        std::vector<int>(indices, indices + numIndices), texture});
    return handle;
}

void RmlUiRenderInterface::RenderCompiledGeometry(Rml::CompiledGeometryHandle geometry,
    const Rml::Vector2f& translation)
{
    const auto found = geometry_.find(geometry);
    if (found == geometry_.end()) return;
    Append(found->second.vertices.data(), static_cast<int>(found->second.vertices.size()),
        found->second.indices.data(), static_cast<int>(found->second.indices.size()),
        found->second.texture, translation);
}

void RmlUiRenderInterface::ReleaseCompiledGeometry(Rml::CompiledGeometryHandle geometry)
{
    geometry_.erase(geometry);
}

bool RmlUiRenderInterface::LoadTexture(Rml::TextureHandle& textureHandle,
    Rml::Vector2i& textureDimensions, const Rml::String& source)
{
    textureHandle = 0;
    textureDimensions = {0, 0};
    if (!initialized_ || !submission_ || !files_ || source.empty()) return false;
    const auto fail = [&](std::string message)
    {
        if (diagnostics_)
            diagnostics_->push_back({UiDiagnosticCode::TextureLoadFailed,
                UiDiagnosticSeverity::Error, std::move(message), source});
        return false;
    };

    // RmlUi caches each resolved source. Use the same verified file interface as
    // documents and styles, including virtual mounts and their independent cursors.
    const auto handle = files_->Open(source);
    if (!handle) return fail("Could not open UI texture.");
    struct CloseFile
    {
        Rml::FileInterface& files;
        Rml::FileHandle handle;
        ~CloseFile() { files.Close(handle); }
    } close{*files_, handle};
    if (!files_->Seek(handle, 0, SEEK_END)) return fail("Could not seek UI texture.");
    const auto size = files_->Tell(handle);
    if (!size || size > 128u + 4096u * 4096u * 4u || !files_->Seek(handle, 0, SEEK_SET))
        return fail("Invalid UI texture length.");
    std::vector<std::uint8_t> bytes(size);
    if (files_->Read(bytes.data(), size, handle) != size) return fail("Incomplete UI texture read.");
    const auto imported = Resources::TextureImporter::ImportRgba8Dds(bytes, source);
    if (!imported.success) return fail(imported.diagnostic);
    const auto& image = imported.texture;
    const Rml::Vector2i dimensions(static_cast<int>(image.width), static_cast<int>(image.height));
    if (!GenerateTexture(textureHandle, image.mipData.front().data(), dimensions))
        return fail("Could not upload UI texture.");
    textureDimensions = dimensions;
    return true;
}

bool RmlUiRenderInterface::GenerateTexture(Rml::TextureHandle& textureHandle,
    const Rml::byte* source, const Rml::Vector2i& sourceDimensions)
{
    textureHandle = 0;
    if (!submission_ || !source || sourceDimensions.x <= 0 || sourceDimensions.y <= 0) return false;
    SagaRender::RenderOverlayTextureDesc desc;
    desc.width = static_cast<std::uint32_t>(sourceDimensions.x);
    desc.height = static_cast<std::uint32_t>(sourceDimensions.y);
    desc.rowPitchBytes = desc.width * 4u;
    const auto native = submission_->CreateOverlayTextureResource(
        desc, reinterpret_cast<const std::uint8_t*>(source));
    if (!native) return false;
    textureHandle = nextTextureHandle_++;
    textures_.emplace(textureHandle, native);
    return true;
}

void RmlUiRenderInterface::ReleaseTexture(Rml::TextureHandle texture)
{
    const auto found = textures_.find(texture);
    if (found == textures_.end()) return;
    if (recording_) retiredTextures_.push_back(found->second);
    else if (submission_) submission_->DestroyOverlayTextureResource(found->second);
    textures_.erase(found);
}

void RmlUiRenderInterface::EnableScissorRegion(bool enable) { scissorEnabled_ = enable; }
void RmlUiRenderInterface::SetScissorRegion(int x, int y, int width, int height)
{
    scissorX_ = x;
    scissorY_ = y;
    scissorWidth_ = width;
    scissorHeight_ = height;
}

void RmlUiRenderInterface::Append(const Rml::Vertex* vertices, int numVertices,
    const int* indices, int numIndices, Rml::TextureHandle texture,
    const Rml::Vector2f& translation)
{
    if (!vertices || !indices || numVertices <= 0 || numIndices <= 0) return;
    SagaRender::RenderOverlayDrawList list;
    list.vertices.reserve(static_cast<std::size_t>(numVertices));
    for (int index = 0; index < numVertices; ++index)
    {
        SagaRender::RenderOverlayVertex converted;
        converted.pos[0] = vertices[index].position.x + translation.x;
        converted.pos[1] = vertices[index].position.y + translation.y;
        converted.uv[0] = vertices[index].tex_coord.x;
        converted.uv[1] = vertices[index].tex_coord.y;
        const auto& color = vertices[index].colour;
        converted.colorRgba8 = static_cast<std::uint32_t>(color.red) |
            (static_cast<std::uint32_t>(color.green) << 8u) |
            (static_cast<std::uint32_t>(color.blue) << 16u) |
            (static_cast<std::uint32_t>(color.alpha) << 24u);
        list.vertices.push_back(converted);
    }
    list.indices.reserve(static_cast<std::size_t>(numIndices));
    for (int index = 0; index < numIndices; ++index)
    {
        if (indices[index] < 0 || indices[index] >= numVertices) return;
        list.indices.push_back(static_cast<std::uint32_t>(indices[index]));
    }
    SagaRender::RenderOverlayDrawCommand command;
    command.texture = ResolveTexture(texture);
    command.elementCount = static_cast<std::uint32_t>(numIndices);
    command.clipRect = scissorEnabled_
        ? SagaRender::RenderOverlayClipRect{static_cast<float>(scissorX_),
            static_cast<float>(scissorY_), static_cast<float>(scissorX_ + scissorWidth_),
            static_cast<float>(scissorY_ + scissorHeight_)}
        : SagaRender::RenderOverlayClipRect{0.0f, 0.0f,
            static_cast<float>(viewport_.width), static_cast<float>(viewport_.height)};
    list.commands.push_back(command);
    frame_.drawLists.push_back(std::move(list));
}

SagaRender::RenderOverlayTextureHandle RmlUiRenderInterface::ResolveTexture(
    Rml::TextureHandle texture) const noexcept
{
    if (texture == 0) return fallbackTexture_;
    const auto found = textures_.find(texture);
    return found == textures_.end() ? SagaRender::RenderOverlayTextureHandle{} : found->second;
}
} // namespace SagaEngine::UI::Backends
