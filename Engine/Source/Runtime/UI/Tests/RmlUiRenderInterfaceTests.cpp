// SPDX-License-Identifier: MPL-2.0

#include "Backends/RmlUi/RmlUiRenderInterface.h"

#include "Backends/RmlUi/RmlUiVirtualFileInterface.h"
#include "SagaEngine/Resources/VirtualFileSystem.h"
#include "SagaEngine/UI/RuntimeUiBootstrapper.h"
#include "SagaEngine/UI/UiBackendFactory.h"

#include <RmlUi/Core/Core.h>
#include <gtest/gtest.h>
#include <algorithm>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace
{
namespace Render = SagaEngine::Render::Backend;
using SagaEngine::UI::Backends::RmlUiRenderInterface;

class RecordingOverlay final : public Render::IRenderOverlaySubmission
{
public:
    Render::RenderOverlaySubmissionResult InitializeOverlay() override
    { ++initializeCalls; return {initializeStatus, {}}; }
    Render::RenderOverlayTextureHandle CreateOverlayTextureResource(
        const Render::RenderOverlayTextureDesc& desc, const std::uint8_t* pixels) override
    {
        lastTexture = desc;
        if (pixels && desc.width == 2 && desc.height == 1)
        {
            ++imageUploads;
            lastPixels.assign(pixels, pixels + 8);
        }
        return pixels && textureSucceeds ? Render::RenderOverlayTextureHandle{nextTexture++, 3} :
            Render::RenderOverlayTextureHandle{};
    }
    void DestroyOverlayTextureResource(Render::RenderOverlayTextureHandle texture) override
    { destroyed.push_back(texture); }
    Render::RenderOverlaySubmissionResult SubmitOverlayFrame(
        const Render::RenderOverlayFrame& frame) override
    { ++submitCalls; lastFrame = frame; return {submitStatus, {}}; }
    void ShutdownOverlay() override { ++shutdownCalls; }

    Render::RenderOverlaySubmissionStatus initializeStatus =
        Render::RenderOverlaySubmissionStatus::Success;
    Render::RenderOverlaySubmissionStatus submitStatus =
        Render::RenderOverlaySubmissionStatus::Success;
    bool textureSucceeds = true;
    int imageUploads = 0;
    std::vector<std::uint8_t> lastPixels;
    int initializeCalls = 0;
    int submitCalls = 0;
    int shutdownCalls = 0;
    Render::RenderOverlayTextureDesc lastTexture;
    Render::RenderOverlayFrame lastFrame;
    std::vector<Render::RenderOverlayTextureHandle> destroyed;
    std::uint32_t nextTexture = 7;
};

std::vector<std::uint8_t> TwoPixels()
{
    std::ifstream file(std::filesystem::path(SAGA_SOURCE_ROOT) /
        "Tests/Fixtures/RuntimeUi/two-pixels.dds", std::ios::binary);
    std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(file), {}};
    if (bytes.size() != 136) throw std::runtime_error("Missing RGBA8 DDS fixture");
    return bytes;
}

TEST(RmlUiRenderInterfaceTests, LinkedCoreMatchesSelectedBackend)
{
    const auto version = Rml::GetVersion();
    EXPECT_EQ(version.find("6.3"), 0u) << version;
}

TEST(RmlUiRenderInterfaceTests, DocumentColorsReachTheOverlayWithStraightAlpha)
{
    using namespace SagaEngine;
    auto memory = std::make_shared<Resources::MemoryVirtualFileSystemBackend>();
    auto files = std::make_shared<Resources::VirtualFileSystem>();
    ASSERT_TRUE(files->Mount("/ui", memory).Succeeded());
    const std::string rml =
        "<rml><head><link type='text/rcss' href='color.rcss'/></head>"
        "<body><div id='swatch'/></body></rml>";
    const std::string style =
        "#swatch { display: block; width: 40px; height: 32px; "
        "--accent: #ff000080; background-color: var(--accent); }";
    ASSERT_TRUE(memory->SetFile("color.rml", {rml.begin(), rml.end()}).Succeeded());
    ASSERT_TRUE(memory->SetFile("color.rcss", {style.begin(), style.end()}).Succeeded());
    RecordingOverlay overlay;
    const auto firstTexture = overlay.nextTexture;
    for (int session = 0; session < 2; ++session)
    {
        UI::UiRuntimeBootstrapRequest request;
        request.backend = UI::Backends::CreateRmlUiUiBackend();
        request.overlaySubmission = &overlay;
        request.viewport = {320, 240, 1.f};
        request.startupScreenId = UI::UiScreenId::FromString("screen");
        request.startupDocumentId = UI::UiDocumentId::FromContent("color");
        request.virtualFileSystem = files;
        request.verifiedDocuments.emplace("color", "/ui/color.rml");
        request.verifiedResourcePaths = {"/ui/color.rml", "/ui/color.rcss"};
        auto ui = UI::BootstrapRuntimeUi(std::move(request)).context;
        ASSERT_TRUE(ui);
        ASSERT_TRUE(ui->Update(0.016));
        ASSERT_TRUE(ui->Render());
        ASSERT_EQ(overlay.submitCalls, session + 1);
        bool found = false;
        for (const auto& list : overlay.lastFrame.drawLists)
            for (const auto& vertex : list.vertices)
                if (vertex.colorRgba8 == 0x800000ffu) found = true;
        EXPECT_TRUE(found) << "Half-transparent red must not be multiplied by alpha twice";
        ui.reset();
        EXPECT_EQ(overlay.shutdownCalls, session + 1);
        EXPECT_EQ(overlay.destroyed.size(), overlay.nextTexture - firstTexture);
    }
}

TEST(RmlUiRenderInterfaceTests, ReinitializationDropsThePreviousViewportClip)
{
    RecordingOverlay overlay;
    RmlUiRenderInterface adapter;
    adapter.Configure(&overlay, {320, 200, 1.f});
    ASSERT_TRUE(adapter.Initialize());
    adapter.EnableScissorRegion(true);
    adapter.SetScissorRegion(7, 10, 20, 30);
    adapter.Shutdown();

    adapter.Configure(&overlay, {640, 480, 1.f});
    ASSERT_TRUE(adapter.Initialize());
    adapter.BeginFrame();
    Rml::Vertex vertices[3];
    for (auto& vertex : vertices)
    {
        vertex.position = {0, 0};
        vertex.tex_coord = {0, 0};
        vertex.colour = {255, 255, 255, 255};
    }
    int indices[] = {0, 1, 2};
    adapter.RenderGeometry(vertices, 3, indices, 3, 0, {0, 0});
    SagaEngine::UI::UiRenderStats stats;
    ASSERT_TRUE(adapter.EndFrame(stats));
    ASSERT_EQ(overlay.lastFrame.drawLists.size(), 1u);
    const auto& clip = overlay.lastFrame.drawLists.front().commands.front().clipRect;
    EXPECT_FLOAT_EQ(clip.left, 0.f);
    EXPECT_FLOAT_EQ(clip.top, 0.f);
    EXPECT_FLOAT_EQ(clip.right, 640.f);
    EXPECT_FLOAT_EQ(clip.bottom, 480.f);
    adapter.Shutdown();
}

TEST(RmlUiRenderInterfaceTests, VerifiedImageSharesOneUploadAndReleasesExactlyOnce)
{
    using namespace SagaEngine;
    auto memory = std::make_shared<Resources::MemoryVirtualFileSystemBackend>();
    auto files = std::make_shared<Resources::VirtualFileSystem>();
    ASSERT_TRUE(files->Mount("/ui", memory).Succeeded());
    const std::string rml = "<rml><head/><body><img id='icon' src='icon.dds'/>"
                            "<img src='icon.dds'/></body></rml>";
    ASSERT_TRUE(memory->SetFile("hud.rml", {rml.begin(), rml.end()}).Succeeded());
    ASSERT_TRUE(memory->SetFile("icon.dds", TwoPixels()).Succeeded());
    RecordingOverlay overlay;
    UI::UiRuntimeBootstrapRequest request;
    request.backend = UI::Backends::CreateRmlUiUiBackend();
    request.overlaySubmission = &overlay;
    request.viewport = {640, 480, 1.f};
    request.startupScreenId = UI::UiScreenId::FromString("hud");
    request.startupDocumentId = UI::UiDocumentId::FromContent("hud");
    request.virtualFileSystem = files;
    request.verifiedDocuments.emplace("hud", "/ui/hud.rml");
    request.verifiedResourcePaths = {"/ui/hud.rml", "/ui/icon.dds"};
    auto ui = UI::BootstrapRuntimeUi(std::move(request)).context;
    ASSERT_TRUE(ui);
    for (int frame = 0; frame < 3; ++frame)
    {
        ASSERT_TRUE(ui->Update(0.016));
        ASSERT_TRUE(ui->Render());
    }
    EXPECT_EQ(overlay.imageUploads, 1);
    EXPECT_EQ(overlay.lastPixels, (std::vector<std::uint8_t>{255, 0, 32, 128, 9, 8, 7, 0}));
    const auto bounds = ui->ElementBounds(UI::UiScreenId::FromString("hud"), "icon");
    ASSERT_TRUE(bounds);
    EXPECT_FLOAT_EQ(bounds->width, 2);
    EXPECT_FLOAT_EQ(bounds->height, 1);
    ui.reset();
    EXPECT_EQ(std::count(overlay.destroyed.begin(), overlay.destroyed.end(),
        Render::RenderOverlayTextureHandle{8, 3}), 1);
}

TEST(RmlUiRenderInterfaceTests, RejectsInvalidImagesBeforeUploadAndResetsOutputs)
{
    using namespace SagaEngine;
    RecordingOverlay overlay;
    RmlUiRenderInterface adapter;
    auto memory = std::make_shared<Resources::MemoryVirtualFileSystemBackend>();
    auto vfs = std::make_shared<Resources::VirtualFileSystem>();
    ASSERT_TRUE(vfs->Mount("/ui", memory).Succeeded());
    UI::UiBackendConfig config;
    config.virtualFileSystem = vfs;
    config.verifiedResourcePaths = {"/ui/icon.dds"};
    std::vector<UI::UiDiagnostic> diagnostics;
    UI::Backends::RmlUiVirtualFileInterface files(config, diagnostics);
    adapter.Configure(&overlay, {640, 480, 1.f}, &files, &diagnostics);
    ASSERT_TRUE(adapter.Initialize());
    const auto reject = [&](const char* name)
    {
        Rml::TextureHandle texture = 77;
        Rml::Vector2i size(7, 8);
        EXPECT_FALSE(adapter.LoadTexture(texture, size, name));
        EXPECT_EQ(texture, 0u);
        EXPECT_EQ(size.x, 0);
        EXPECT_EQ(size.y, 0);
        ASSERT_FALSE(diagnostics.empty());
        EXPECT_EQ(diagnostics.back().code, UI::UiDiagnosticCode::TextureLoadFailed);
    };
    ASSERT_TRUE(memory->SetFile("outside.dds", TwoPixels()).Succeeded());
    reject("/ui/outside.dds");
    reject("/ui/icon.dds");
    for (const auto offset : {0, 17, 20, 28, 76, 80, 92, 107, 112})
    {
        auto damaged = TwoPixels();
        damaged[offset] ^= 0xff;
        ASSERT_TRUE(memory->SetFile("icon.dds", damaged).Succeeded());
        reject("/ui/icon.dds");
    }
    auto partial = TwoPixels();
    partial.pop_back();
    ASSERT_TRUE(memory->SetFile("icon.dds", partial).Succeeded());
    reject("/ui/icon.dds");
    EXPECT_EQ(overlay.imageUploads, 0);
    ASSERT_TRUE(memory->SetFile("icon.dds", TwoPixels()).Succeeded());
    overlay.textureSucceeds = false;
    reject("/ui/icon.dds");
    overlay.textureSucceeds = true;
    Rml::TextureHandle texture{};
    Rml::Vector2i size;
    adapter.BeginFrame();
    ASSERT_TRUE(adapter.LoadTexture(texture, size, "/ui/icon.dds"));
    EXPECT_EQ(overlay.lastTexture.rowPitchBytes, 8u);
    adapter.ReleaseTexture(texture);
    EXPECT_TRUE(overlay.destroyed.empty());
    UI::UiRenderStats stats;
    ASSERT_TRUE(adapter.EndFrame(stats));
    EXPECT_EQ(overlay.destroyed.size(), 1u);
    adapter.Shutdown();
    EXPECT_EQ(overlay.destroyed.size(), 2u);
}

TEST(RmlUiRenderInterfaceTests, ConvertsGeometryTextureTranslationAndScissor)
{
    RecordingOverlay overlay;
    RmlUiRenderInterface adapter;
    adapter.Configure(&overlay, {800, 600, 2.0F});
    ASSERT_TRUE(adapter.Initialize());
    std::array<Rml::byte, 16> pixels{};
    Rml::TextureHandle texture = 0;
    ASSERT_TRUE(adapter.GenerateTexture(texture, pixels.data(), {2, 2}));
    EXPECT_NE(texture, 0u);

    Rml::Vertex vertices[3];
    vertices[0].position = {1.0F, 2.0F};
    vertices[0].tex_coord = {0.25F, 0.5F};
    vertices[0].colour = {1, 2, 3, 4};
    vertices[1].position = {4.0F, 5.0F};
    vertices[2].position = {7.0F, 8.0F};
    int indices[3] = {0, 1, 2};
    adapter.BeginFrame();
    adapter.EnableScissorRegion(true);
    adapter.SetScissorRegion(10, 20, 30, 40);
    adapter.RenderGeometry(vertices, 3, indices, 3, texture, {5.0F, 7.0F});
    SagaEngine::UI::UiRenderStats stats;
    ASSERT_TRUE(adapter.EndFrame(stats));

    ASSERT_EQ(overlay.submitCalls, 1);
    ASSERT_EQ(overlay.lastFrame.drawLists.size(), 1u);
    const auto& list = overlay.lastFrame.drawLists.front();
    EXPECT_FLOAT_EQ(list.vertices[0].pos[0], 6.0F);
    EXPECT_FLOAT_EQ(list.vertices[0].pos[1], 9.0F);
    EXPECT_EQ(list.vertices[0].colorRgba8, 0x04030201u);
    EXPECT_EQ(list.indices, (std::vector<std::uint32_t>{0, 1, 2}));
    EXPECT_EQ(list.commands.front().texture, (Render::RenderOverlayTextureHandle{8, 3}));
    EXPECT_FLOAT_EQ(list.commands.front().clipRect.left, 10.0F);
    EXPECT_FLOAT_EQ(list.commands.front().clipRect.bottom, 60.0F);
    EXPECT_FLOAT_EQ(overlay.lastFrame.displaySize[0], 800.0F);
    EXPECT_FLOAT_EQ(overlay.lastFrame.displaySize[1], 600.0F);
    EXPECT_FLOAT_EQ(overlay.lastFrame.framebufferScale[0], 1.0F);
    EXPECT_FLOAT_EQ(overlay.lastFrame.framebufferScale[1], 1.0F);
    EXPECT_EQ(stats.drawCallCount, 1u);
    EXPECT_EQ(stats.textureCount, 1u);

    adapter.Shutdown();
    adapter.Shutdown();
    EXPECT_EQ(overlay.destroyed.size(), 2u);
    EXPECT_EQ(overlay.shutdownCalls, 1);
}

TEST(RmlUiRenderInterfaceTests, AtlasReplacementDuringFrameWaitsForSubmission)
{
    RecordingOverlay overlay;
    RmlUiRenderInterface adapter;
    adapter.Configure(&overlay, {640, 480, 1.0F});
    ASSERT_TRUE(adapter.Initialize());
    Rml::TextureHandle texture{};
    std::array<Rml::byte, 4> pixels{};
    ASSERT_TRUE(adapter.GenerateTexture(texture, pixels.data(), {1, 1}));
    Rml::Vertex vertices[3];
    for (auto& vertex : vertices)
    {
        vertex.position = {0, 0};
        vertex.tex_coord = {0, 0};
        vertex.colour = {255, 255, 255, 255};
    }
    int indices[]{0, 1, 2};
    adapter.BeginFrame();
    adapter.RenderGeometry(vertices, 3, indices, 3, texture, {0, 0});
    adapter.ReleaseTexture(texture);
    EXPECT_TRUE(overlay.destroyed.empty());
    SagaEngine::UI::UiRenderStats stats;
    ASSERT_TRUE(adapter.EndFrame(stats));
    ASSERT_EQ(overlay.destroyed.size(), 1u);
    EXPECT_EQ(overlay.destroyed.front(), overlay.lastFrame.drawLists[0].commands[0].texture);
    adapter.Shutdown();
}

TEST(RmlUiRenderInterfaceTests, HandlesCompiledGeometryMinimizeAndInjectedFailures)
{
    RecordingOverlay overlay;
    RmlUiRenderInterface adapter;
    overlay.initializeStatus = Render::RenderOverlaySubmissionStatus::NotReady;
    adapter.Configure(&overlay, {640, 480, 1.0F});
    EXPECT_FALSE(adapter.Initialize());
    overlay.initializeStatus = Render::RenderOverlaySubmissionStatus::Success;
    ASSERT_TRUE(adapter.Initialize());

    Rml::Vertex vertices[3];
    int indices[3] = {0, 1, 2};
    const auto geometry = adapter.CompileGeometry(vertices, 3, indices, 3, 0);
    ASSERT_NE(geometry, 0u);
    adapter.BeginFrame();
    adapter.RenderCompiledGeometry(geometry, Rml::Vector2f(0.0F, 0.0F));
    overlay.submitStatus = Render::RenderOverlaySubmissionStatus::SubmissionFailure;
    SagaEngine::UI::UiRenderStats stats;
    EXPECT_FALSE(adapter.EndFrame(stats));
    ASSERT_EQ(overlay.lastFrame.drawLists.size(), 1U);
    EXPECT_EQ(overlay.lastFrame.drawLists.front().commands.front().texture,
              (Render::RenderOverlayTextureHandle{7, 3}));
    adapter.SetViewport({0, 0, 1.0F});
    adapter.BeginFrame();
    adapter.RenderCompiledGeometry(geometry, Rml::Vector2f(0.0F, 0.0F));
    EXPECT_TRUE(adapter.EndFrame(stats));
    EXPECT_EQ(overlay.submitCalls, 1);
    adapter.ReleaseCompiledGeometry(geometry);
    adapter.Shutdown();
}

} // namespace
