// SPDX-License-Identifier: MPL-2.0
#include "Backends/RmlUi/RmlUiVirtualFileInterface.h"
#include "SagaEngine/UI/RuntimeUiBootstrapper.h"
#include "SagaEngine/UI/UiBackendFactory.h"
#include "SagaEngine/Resources/VirtualFileSystem.h"

#include <gtest/gtest.h>
#include <array>
#include <filesystem>
#include <limits>
#include <fstream>
#include <string_view>

namespace SagaEngine::UI
{
namespace
{
constexpr auto document = R"(<rml><head><title>Inventory</title>
<link type="text/rcss" href="theme.rcss"/></head>
<body><div id="slot"></div></body></rml>)";
constexpr auto style = "#slot { display: block; width: 137px; height: 39px; }";

class UiVirtualResourceTests : public ::testing::Test
{
protected:
    std::shared_ptr<Resources::VirtualFileSystem> files =
        std::make_shared<Resources::VirtualFileSystem>();
    std::shared_ptr<Resources::MemoryVirtualFileSystemBackend> memory =
        std::make_shared<Resources::MemoryVirtualFileSystemBackend>();
    const UiScreenId screen = UiScreenId::FromString("inventory");

    void Write(std::string_view path, std::string_view text)
    {
        ASSERT_TRUE(memory->SetFile(path, {text.begin(), text.end()}).Succeeded());
    }

    void SetUp() override
    {
        ASSERT_TRUE(files->Mount("/pack", memory).Succeeded());
        Write("view/inventory.rml", document);
        Write("view/theme.rcss", style);
    }

    UiRuntimeBootstrapRequest Request()
    {
        UiRuntimeBootstrapRequest request;
        request.backend = Backends::CreateRmlUiUiBackend();
        request.viewport = {640, 480, 1.f};
        request.startupScreenId = screen;
        request.startupDocumentId = UiDocumentId::FromContent("view/inventory");
        request.virtualFileSystem = files;
        request.verifiedDocuments.emplace("view/inventory", "/pack/view/inventory.rml");
        request.verifiedResourcePaths = {"/pack/view/inventory.rml", "/pack/view/theme.rcss"};
        return request;
    }
};

TEST_F(UiVirtualResourceTests, SameLogicalScreenAndRelativeStyleInLooseAndVirtualContent)
{
    const auto dir = std::filesystem::temp_directory_path() / "SagaUiVirtualResourceTests";
    std::filesystem::create_directories(dir / "UI/view");
    std::ofstream(dir / "UI/view/inventory.rml") << document;
    std::ofstream(dir / "UI/view/theme.rcss") << style;
    auto request = Request();
    request.contentRoot = dir;
    request.virtualFileSystem.reset();
    request.verifiedDocuments.clear();
    request.verifiedResourcePaths.clear();
    auto loose = BootstrapRuntimeUi(std::move(request));
    ASSERT_TRUE(loose.context);
    loose.context->Update(0.016);
    const auto original = loose.context->ElementBounds(screen, "slot");
    ASSERT_TRUE(original);
    EXPECT_FLOAT_EQ(original->width, 137.f);
    EXPECT_FLOAT_EQ(original->height, 39.f);
    loose.context.reset();
    std::filesystem::remove(dir / "UI/view/inventory.rml");
    std::filesystem::remove(dir / "UI/view/theme.rcss");

    auto package = BootstrapRuntimeUi(Request());
    ASSERT_TRUE(package.context);
    package.context->Update(0.016);
    const auto slot = package.context->ElementBounds(screen, "slot");
    ASSERT_TRUE(slot);
    EXPECT_FLOAT_EQ(slot->width, original->width);
    EXPECT_FLOAT_EQ(slot->height, original->height);
}

TEST_F(UiVirtualResourceTests, RejectsUnlistedStylesEvenWhenMountedAndRecovers)
{
    auto request = Request();
    request.verifiedResourcePaths.pop_back();
    auto denied = BootstrapRuntimeUi(std::move(request));
    EXPECT_FALSE(denied.context);
    ASSERT_FALSE(denied.diagnostics.empty());
    EXPECT_EQ(denied.diagnostics.back().path.generic_string(), "/pack/view/theme.rcss");
    EXPECT_TRUE(BootstrapRuntimeUi(Request()).context);
}

TEST_F(UiVirtualResourceTests, MissingStyleCannotSilentlyFallBackToUnstyledMarkup)
{
    Write("view/inventory.rml", R"(<rml><head><title>Missing</title>
<link type="text/rcss" href="gone.rcss"/></head><body/></rml>)");
    auto request = Request();
    request.verifiedResourcePaths.push_back("/pack/view/gone.rcss");
    auto result = BootstrapRuntimeUi(std::move(request));
    EXPECT_FALSE(result.context);
    ASSERT_FALSE(result.diagnostics.empty());
    EXPECT_EQ(result.diagnostics.back().path.generic_string(), "/pack/view/gone.rcss");
}

TEST_F(UiVirtualResourceTests, RejectsAmbiguousOrMixedSourcesBeforeOpeningTheBackend)
{
    auto reject = [](UiRuntimeBootstrapRequest request)
    {
        auto result = BootstrapRuntimeUi(std::move(request));
        EXPECT_FALSE(result.context);
        ASSERT_FALSE(result.diagnostics.empty());
        EXPECT_EQ(result.diagnostics.back().code,
            UiRuntimeBootstrapDiagnosticCode::InvalidVerifiedResources);
    };
    for (const auto* invalid : {"local.rml", "/pack/../local.rml", "/pack/./local.rml",
                                "/pack/", "/pack/C:/local.rml", "/"})
    {
        auto request = Request();
        request.verifiedResourcePaths.emplace_back(invalid);
        reject(std::move(request));
    }
    auto mixed = Request();
    mixed.contentRoot = ".";
    reject(std::move(mixed));
    auto empty = Request();
    empty.verifiedDocuments.clear();
    empty.verifiedResourcePaths.clear();
    reject(std::move(empty));
}

TEST_F(UiVirtualResourceTests, HeadlessDocumentReadsUseTheSameSourceAndExactTable)
{
    auto request = Request();
    request.backend = std::make_unique<NullUiBackend>();
    auto result = BootstrapRuntimeUi(std::move(request));
    ASSERT_TRUE(result.context);
    auto missing = Request();
    missing.backend = std::make_unique<NullUiBackend>();
    missing.verifiedDocuments.at("view/inventory") = "/pack/view/missing.rml";
    missing.verifiedResourcePaths.push_back("/pack/view/missing.rml");
    EXPECT_FALSE(BootstrapRuntimeUi(std::move(missing)).context);
}

TEST_F(UiVirtualResourceTests, ManualScreenReadsOnDemandAndReleasesSourceOnShutdown)
{
    auto request = Request();
    request.screens.push_back({screen, request.startupDocumentId, UiScreenLoadPolicy::Manual, false});
    request.verifiedDocuments.at("view/inventory") = "/pack/view/later.rml";
    request.verifiedResourcePaths.push_back("/pack/view/later.rml");
    auto result = BootstrapRuntimeUi(std::move(request));
    ASSERT_TRUE(result.context);
    Write("view/later.rml", document);
    std::weak_ptr<Resources::VirtualFileSystem> lifetime = files;
    files.reset();
    ASSERT_TRUE(result.context->Screens().ShowScreen(screen).Succeeded());
    result.context->Shutdown();
    EXPECT_TRUE(lifetime.expired());
}
TEST_F(UiVirtualResourceTests, RejectedConcurrentBootDoesNotReleaseActiveSource)
{
    auto first = BootstrapRuntimeUi(Request());
    ASSERT_TRUE(first.context);
    auto other = BootstrapRuntimeUi(Request());
    EXPECT_FALSE(other.context);
    first.context->Update(0.016);
    EXPECT_TRUE(first.context->ElementBounds(screen, "slot"));
    first.context->Shutdown();
    EXPECT_TRUE(BootstrapRuntimeUi(Request()).context);
}

TEST_F(UiVirtualResourceTests, FailedFontReadReportsItsVirtualPathAndAllowsRetry)
{
    auto request = Request();
    request.fontPaths.emplace_back("/pack/fonts/missing.ttf");
    request.verifiedResourcePaths.push_back(request.fontPaths.front());
    auto result = BootstrapRuntimeUi(std::move(request));
    EXPECT_FALSE(result.context);
    ASSERT_FALSE(result.diagnostics.empty());
    EXPECT_EQ(result.diagnostics.back().path.generic_string(), "/pack/fonts/missing.ttf");
    EXPECT_TRUE(BootstrapRuntimeUi(Request()).context);
}

TEST_F(UiVirtualResourceTests, VerifiedNativeFilesAlsoRejectUnlistedLinkedStyles)
{
    const auto dir = std::filesystem::temp_directory_path() / "SagaUiVerifiedStyleTest";
    std::filesystem::create_directories(dir);
    std::ofstream(dir / "inventory.rml") << document;
    std::ofstream(dir / "theme.rcss") << style;
    auto request = Request();
    request.virtualFileSystem.reset();
    request.verifiedDocuments.at("view/inventory") = dir / "inventory.rml";
    request.verifiedResourcePaths = {dir / "inventory.rml"};
    auto result = BootstrapRuntimeUi(std::move(request));
    EXPECT_FALSE(result.context);
    ASSERT_FALSE(result.diagnostics.empty());
    EXPECT_EQ(result.diagnostics.back().path.filename(), "theme.rcss");
    std::filesystem::remove(dir / "inventory.rml");
    std::filesystem::remove(dir / "theme.rcss");
}

TEST_F(UiVirtualResourceTests, RepeatedTemplatesKeepTheOwnersFocusAndInheritTheProjectTheme)
{
    Write("view/inventory.rml", R"(<rml><head>
        <link type="text/template" href="mark.rml"/>
        <link type="text/rcss" href="theme.rcss"/></head><body>
        <button id="left"><template src="mark"/></button>
        <button id="right"><template src="mark"/></button></body></rml>)");
    Write("view/mark.rml", R"(<template name="mark"><head>
        <link type="text/rcss" href="row.rcss"/></head>
        <body><span class="mark"></span></body></template>)");
    Write("view/row.rcss", R"(button { display: block; width: var(--row-width); height: 36px; }
        .mark { display: block; width: 100%; height: 100%; pointer-events: none; })");
    Write("view/theme.rcss", "body { --row-width: 112px; } #right { --row-width: 165px; }");
    auto request = Request();
    request.verifiedResourcePaths.push_back("/pack/view/mark.rml");
    request.verifiedResourcePaths.push_back("/pack/view/row.rcss");
    auto package = BootstrapRuntimeUi(std::move(request));
    ASSERT_TRUE(package.context);
    auto& context = *package.context;
    ASSERT_TRUE(context.Update(0.016));
    UiInputCaptureState capture;
    capture.mouseCaptured = true;
    capture.focusedSurface.screenId = screen;
    context.InputRouter().SetCaptureState(capture);
    for (const std::string id : {"left", "right"})
    {
        const auto box = context.ElementBounds(screen, id);
        ASSERT_TRUE(box);
        EXPECT_FLOAT_EQ(box->width, id == "left" ? 112.f : 165.f);
        Input::RawInputFrame click;
        const int x = static_cast<int>(box->x + 8), y = static_cast<int>(box->y + 8);
        click.mouseButtons = {{Input::MouseButton::Left, true, x, y, 1, 1},
                              {Input::MouseButton::Left, false, x, y, 1, 2}};
        (void)context.RouteInputFrame(click, {});
        EXPECT_EQ(context.Interaction().focusedId, id);
    }
}

TEST_F(UiVirtualResourceTests, CursorReadsAreIndependentBoundedAndBinarySafe)
{
    UiBackendConfig config;
    config.virtualFileSystem = files;
    config.verifiedResourcePaths = {"/pack/data"};
    ASSERT_TRUE(memory->SetFile("data", {1, 0, 3, 255}).Succeeded());
    std::vector<UiDiagnostic> diagnostics;
    Backends::RmlUiVirtualFileInterface reader(config, diagnostics);
    const auto a = reader.Open("/pack/data");
    const auto b = reader.Open("/pack/data");
    ASSERT_NE(a, 0u);
    ASSERT_NE(b, 0u);
    EXPECT_NE(a, b);
    EXPECT_EQ(reader.Length(a), 4u);
    std::array<unsigned char, 6> bytes{};
    EXPECT_EQ(reader.Read(bytes.data(), bytes.size(), a), 4u);
    EXPECT_EQ(bytes[1], 0);
    EXPECT_EQ(bytes[3], 255);
    EXPECT_EQ(reader.Tell(b), 0u);
    EXPECT_EQ(reader.Read(bytes.data(), 1, a), 0u);
    EXPECT_TRUE(reader.Seek(a, -1, SEEK_END));
    EXPECT_FALSE(reader.Seek(a, (std::numeric_limits<long>::min)(), SEEK_CUR));
    EXPECT_FALSE(reader.Seek(a, 5, SEEK_SET));
    EXPECT_FALSE(reader.Seek(a, 1, SEEK_END));
    EXPECT_EQ(reader.Tell(a), 3u);
    EXPECT_TRUE(reader.Seek(a, -2, SEEK_CUR));
    EXPECT_EQ(reader.Tell(a), 1u);
    reader.Close(a);
    EXPECT_FALSE(reader.Seek(a, 0, SEEK_SET));
    EXPECT_EQ(reader.Read(bytes.data(), 1, a), 0u);
    EXPECT_EQ(reader.Read(bytes.data(), 1, b), 1u);
    reader.Close(b);
    EXPECT_TRUE(diagnostics.empty());
}

TEST_F(UiVirtualResourceTests, VirtualSourceNeverFallsThroughToNativeFiles)
{
    UiBackendConfig config;
    config.virtualFileSystem = files;
    config.verifiedResourcePaths = {"/pack/view/theme.rcss"};
    std::vector<std::uint8_t> bytes;
    std::string error;
    ASSERT_TRUE(config.ReadVirtualResource("/pack/view/theme.rcss", bytes, error));
    EXPECT_FALSE(bytes.empty());
    EXPECT_FALSE(config.ReadVirtualResource("/pack/view/inventory.rml", bytes, error));
    EXPECT_TRUE(bytes.empty());
    EXPECT_FALSE(error.empty());
    EXPECT_FALSE(config.ReadVirtualResource("theme.rcss", bytes, error));
    EXPECT_FALSE(config.ReadVirtualResource("/pack/view/../view/theme.rcss", bytes, error));
}
} // namespace
} // namespace SagaEngine::UI
