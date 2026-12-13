// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeBackendBoundaryTests.cpp
/// @brief Guards private ownership of native render and persistence backends.

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace
{
bool IsCppFile(const std::filesystem::path& path)
{
    const auto extension = path.extension().string();
    return extension == ".h" || extension == ".hh" ||
           extension == ".hpp" || extension == ".hxx" ||
           extension == ".c" || extension == ".cc" ||
           extension == ".cpp" || extension == ".cxx";
}

bool IsHeader(const std::filesystem::path& path)
{
    const auto extension = path.extension().string();
    return extension == ".h" || extension == ".hh" ||
           extension == ".hpp" || extension == ".hxx";
}

std::string ReadText(const std::filesystem::path& path)
{
    std::ifstream input(path);
    std::ostringstream buffer;
    buffer << input.rdbuf();
    return buffer.str();
}

std::string StripCommentsAndLiterals(std::string_view text)
{
    enum class State
    {
        Code,
        LineComment,
        BlockComment,
        StringLiteral,
        CharLiteral,
    };

    std::string result(text);
    State state = State::Code;
    bool escaped = false;
    for (std::size_t i = 0; i < result.size(); ++i)
    {
        const char c = result[i];
        const char next = i + 1 < result.size() ? result[i + 1] : '\0';
        switch (state)
        {
        case State::Code:
            if (c == '/' && next == '/')
            {
                result[i] = result[i + 1] = ' ';
                ++i;
                state = State::LineComment;
            }
            else if (c == '/' && next == '*')
            {
                result[i] = result[i + 1] = ' ';
                ++i;
                state = State::BlockComment;
            }
            else if (c == '"')
            {
                result[i] = ' ';
                escaped = false;
                state = State::StringLiteral;
            }
            else if (c == '\'')
            {
                result[i] = ' ';
                escaped = false;
                state = State::CharLiteral;
            }
            break;
        case State::LineComment:
            if (c == '\n')
            {
                state = State::Code;
            }
            else
            {
                result[i] = ' ';
            }
            break;
        case State::BlockComment:
            if (c == '*' && next == '/')
            {
                result[i] = result[i + 1] = ' ';
                ++i;
                state = State::Code;
            }
            else if (c != '\n')
            {
                result[i] = ' ';
            }
            break;
        case State::StringLiteral:
        case State::CharLiteral:
            if (c != '\n')
            {
                result[i] = ' ';
            }
            if (!escaped &&
                ((state == State::StringLiteral && c == '"') ||
                 (state == State::CharLiteral && c == '\'')))
            {
                state = State::Code;
            }
            escaped = !escaped && c == '\\';
            if (c != '\\')
            {
                escaped = false;
            }
            break;
        }
    }
    return result;
}

bool HasAnyToken(
    std::string_view text,
    std::initializer_list<std::string_view> tokens)
{
    for (const auto token : tokens)
    {
        if (text.find(token) != std::string_view::npos)
        {
            return true;
        }
    }
    return false;
}

std::string Relative(const std::filesystem::path& path)
{
    return std::filesystem::relative(
               path, std::filesystem::path(SAGA_SOURCE_ROOT))
        .generic_string();
}
} // namespace

TEST(RuntimeBackendBoundaryTests, DiligentSourcesStayInRhiOrRenderPrivateOrWhiteboxTests)
{
    const auto runtimeRoot =
        std::filesystem::path(SAGA_SOURCE_ROOT) / "Engine/Source/Runtime";
    std::vector<std::string> offenders;
    std::size_t diligentSourceCount = 0;
    for (const auto& entry :
         std::filesystem::recursive_directory_iterator(runtimeRoot))
    {
        if (!entry.is_regular_file() || !IsCppFile(entry.path()))
        {
            continue;
        }

        const auto relative = Relative(entry.path());
        const auto code = StripCommentsAndLiterals(ReadText(entry.path()));
        const bool isDiligentSource =
            relative.find("Diligent") != std::string::npos ||
            HasAnyToken(code, {"Diligent::", "RefCntAutoPtr<"});
        if (!isDiligentSource)
        {
            continue;
        }

        ++diligentSourceCount;
        const bool ownedByRhiPrivate =
            relative.rfind("Engine/Source/Runtime/RHI/Private/", 0) == 0;
        const bool ownedByRenderPrivate =
            relative.rfind("Engine/Source/Runtime/Render/Private/", 0) == 0;
        const bool ownedByRhiWhitebox =
            relative.rfind("Engine/Source/Runtime/RHI/Tests/", 0) == 0;
        const bool ownedByRenderWhitebox =
            relative.rfind("Engine/Source/Runtime/Render/Tests/", 0) == 0;
        if (!ownedByRhiPrivate && !ownedByRenderPrivate &&
            !ownedByRhiWhitebox && !ownedByRenderWhitebox)
        {
            offenders.push_back(relative);
        }
    }

    EXPECT_GT(diligentSourceCount, 0u);
    EXPECT_TRUE(offenders.empty())
        << "Diligent source escaped RHI/Render Private or module Tests ownership: "
        << (offenders.empty() ? "" : offenders.front());
}

TEST(RuntimeBackendBoundaryTests, DiligentDeviceFactoryIsTheOnlyNativeLifecycleCreator)
{
    const auto runtimeRoot =
        std::filesystem::path(SAGA_SOURCE_ROOT) / "Engine/Source/Runtime";
    const std::string expectedOwner =
        "Engine/Source/Runtime/RHI/Private/SagaEngine/Graphics/Backends/"
        "Diligent/Runtime/DiligentDeviceFactory.cpp";
    std::vector<std::string> owners;
    for (const auto& entry :
         std::filesystem::recursive_directory_iterator(runtimeRoot))
    {
        if (!entry.is_regular_file() ||
            entry.path().extension() != ".cpp")
        {
            continue;
        }
        const auto code = StripCommentsAndLiterals(ReadText(entry.path()));
        if (HasAnyToken(
                code,
                {"CreateDeviceAndContexts", "CreateSwapChain",
                 "CreateDeviceAndSwapChain"}))
        {
            owners.push_back(Relative(entry.path()));
        }
    }

    ASSERT_EQ(owners.size(), 1u)
        << "Native Diligent lifecycle creation must have one source owner";
    EXPECT_EQ(owners.front(), expectedOwner);
}

TEST(RuntimeBackendBoundaryTests, SpeculativeRenderPlaceholdersStayAbsent)
{
    const auto root = std::filesystem::path(SAGA_SOURCE_ROOT);
    for (const auto& placeholder : {
             "Engine/Source/Runtime/RHI/Private/SagaEngine/RHI/Backends/"
             "Diligent/BufferDiligent.cpp",
             "Engine/Source/Runtime/RHI/Private/SagaEngine/RHI/Backends/"
             "Diligent/DeviceDiligent.cpp",
             "Engine/Source/Runtime/RHI/Private/SagaEngine/RHI/Backends/"
             "Diligent/ShaderDiligent.cpp",
             "Engine/Source/Runtime/Render/Private/SagaEngine/Render/"
             "RenderPass.cpp",
             "Engine/Source/Runtime/Render/Private/SagaEngine/Render/"
             "RenderPasses/GBufferPass.h",
             "Engine/Source/Runtime/Render/Private/SagaEngine/Render/"
             "RenderPasses/LightingPass.h"})
    {
        EXPECT_FALSE(std::filesystem::exists(root / placeholder)) << placeholder;
    }
}

TEST(RuntimeBackendBoundaryTests, RetiredLegacyRenderSurfacesStayRemoved)
{
    // SagaGraphics is the only Saga RHI. The old IRHI layer and the renderer
    // scaffolding built on it never had a backend and were removed; they must
    // not come back as a second hardware contract.
    const auto root = std::filesystem::path(SAGA_SOURCE_ROOT);
    for (const auto& retired : {
             "Engine/Source/Runtime/RHI/Public/SagaEngine/RHI",
             "Engine/Source/Runtime/RHI/Private/SagaEngine/RHI",
             "Engine/Source/Runtime/Render/Private/SagaEngine/Render/"
             "CommandRecording",
             "Engine/Source/Runtime/Render/Private/SagaEngine/Render/"
             "Renderer.h",
             "Engine/Source/Runtime/Render/Private/SagaEngine/Render/"
             "FrameGraphExecutor.h",
             "Engine/Source/Runtime/Render/Public/SagaEngine/Render/"
             "RenderPipelineConfig.h",
             "Engine/Source/Runtime/Render/Public/SagaEngine/Render/"
             "RenderPasses"})
    {
        EXPECT_FALSE(std::filesystem::exists(root / retired)) << retired;
    }
}

TEST(RuntimeBackendBoundaryTests, LegacyRhiVocabularyStaysOutOfEngineAndTests)
{
    const auto root = std::filesystem::path(SAGA_SOURCE_ROOT);
    std::vector<std::string> offenders;
    for (const auto* scanRoot : {"Engine/Source", "Tests"})
    {
        for (const auto& entry :
             std::filesystem::recursive_directory_iterator(root / scanRoot))
        {
            if (!entry.is_regular_file() || !IsCppFile(entry.path()))
            {
                continue;
            }

            const auto text = ReadText(entry.path());
            std::istringstream lines(text);
            std::string line;
            bool includesLegacy = false;
            while (std::getline(lines, line))
            {
                const auto first = line.find_first_not_of(" \t");
                if (first != std::string::npos &&
                    line.compare(first, 8, "#include") == 0 &&
                    line.find("SagaEngine/RHI/") != std::string::npos)
                {
                    includesLegacy = true;
                }
            }

            const auto code = StripCommentsAndLiterals(text);
            if (includesLegacy ||
                HasAnyToken(code, {"IRHI", "SagaEngine::RHI", "RHI::"}))
            {
                offenders.push_back(Relative(entry.path()));
            }
        }
    }

    EXPECT_TRUE(offenders.empty())
        << "Old RHI vocabulary is retired; use SagaGraphics instead: "
        << ::testing::PrintToString(offenders);
}

TEST(RuntimeBackendBoundaryTests, RenderGraphHeadersExposeNoBackendObjects)
{
    // A pass reaches GPU work through RGPassContext, never through the whole
    // graphics backend, a native device or a Diligent object.
    const auto dir = std::filesystem::path(SAGA_SOURCE_ROOT) /
                     "Engine/Source/Runtime/Render/Public/SagaEngine/Render/"
                     "RenderGraph";
    ASSERT_TRUE(std::filesystem::is_directory(dir));
    for (const auto& entry : std::filesystem::directory_iterator(dir))
    {
        if (!entry.is_regular_file() || !IsHeader(entry.path()))
        {
            continue;
        }
        const auto text = ReadText(entry.path());
        const auto code = StripCommentsAndLiterals(text);
        EXPECT_FALSE(HasAnyToken(
            code,
            {"IGraphicsBackend", "Diligent", "IDeviceContext",
             "IRenderDevice"}))
            << Relative(entry.path());
        EXPECT_EQ(text.find("Backend/GraphicsBackend.h"), std::string::npos)
            << Relative(entry.path());
    }
}

TEST(RuntimeBackendBoundaryTests, WaitForIdleIsLimitedToDiagnosticFrameCapture)
{
    const auto runtimeRoot =
        std::filesystem::path(SAGA_SOURCE_ROOT) / "Engine/Source/Runtime";
    const std::string expectedDiagnosticOwner =
        "Engine/Source/Runtime/Render/Private/SagaEngine/Render/Backend/"
        "Diligent/DiligentFrameCapture.cpp";
    std::vector<std::string> owners;
    for (const auto& entry :
         std::filesystem::recursive_directory_iterator(runtimeRoot))
    {
        if (!entry.is_regular_file() || !IsCppFile(entry.path()))
        {
            continue;
        }
        const auto code = StripCommentsAndLiterals(ReadText(entry.path()));
        if (code.find("WaitForIdle") != std::string::npos)
        {
            owners.push_back(Relative(entry.path()));
        }
    }

    ASSERT_EQ(owners.size(), 1u)
        << "Normal BeginFrame/Submit/EndFrame paths must not globally idle";
    EXPECT_EQ(owners.front(), expectedDiagnosticOwner);
}

TEST(RuntimeBackendBoundaryTests, PersistenceVendorDetailsStayPrivate)
{
    const auto persistenceRoot =
        std::filesystem::path(SAGA_SOURCE_ROOT) /
        "Engine/Source/Runtime/Persistence";
    const auto publicRoot = persistenceRoot / "Public";
    std::vector<std::string> publicOffenders;
    for (const auto& entry :
         std::filesystem::recursive_directory_iterator(publicRoot))
    {
        if (!entry.is_regular_file() || !IsHeader(entry.path()))
        {
            continue;
        }
        const auto code = StripCommentsAndLiterals(ReadText(entry.path()));
        if (HasAnyToken(
                code,
                {"pqxx::", "sw::redis::", "redisContext", "redisReply",
                 "redisAsyncContext"}))
        {
            publicOffenders.push_back(Relative(entry.path()));
        }
    }

    EXPECT_TRUE(publicOffenders.empty())
        << "Persistence public headers expose database vendor types: "
        << (publicOffenders.empty() ? "" : publicOffenders.front());

    const auto postgresqlSource =
        persistenceRoot /
        "Private/SagaEngine/Persistence/Backends/PostgreSQL/PostgreSQLImpl.cpp";
    const auto redisSource =
        persistenceRoot /
        "Private/SagaEngine/Persistence/Backends/Redis/RedisImpl.cpp";
    const auto postgresqlHeader =
        persistenceRoot /
        "Private/SagaEngine/Persistence/Backends/PostgreSQL/PostgreSQLImpl.h";
    const auto redisHeader =
        persistenceRoot /
        "Private/SagaEngine/Persistence/Backends/Redis/RedisImpl.h";
    ASSERT_TRUE(std::filesystem::is_regular_file(postgresqlSource));
    ASSERT_TRUE(std::filesystem::is_regular_file(redisSource));
    ASSERT_TRUE(std::filesystem::is_regular_file(postgresqlHeader));
    ASSERT_TRUE(std::filesystem::is_regular_file(redisHeader));
    EXPECT_FALSE(std::filesystem::exists(
        publicRoot / "SagaEngine/Persistence/Database/PostgreSQLImpl.h"));
    EXPECT_FALSE(std::filesystem::exists(
        publicRoot / "SagaEngine/Persistence/Database/RedisImpl.h"));
    EXPECT_TRUE(HasAnyToken(
        StripCommentsAndLiterals(ReadText(postgresqlSource)), {"pqxx::"}));
    EXPECT_TRUE(HasAnyToken(
        StripCommentsAndLiterals(ReadText(redisSource)), {"sw::redis::"}));

    std::vector<std::string> vendorSourceOffenders;
    for (const auto& entry :
         std::filesystem::recursive_directory_iterator(persistenceRoot))
    {
        if (!entry.is_regular_file() ||
            entry.path().extension() != ".cpp")
        {
            continue;
        }
        const auto code = StripCommentsAndLiterals(ReadText(entry.path()));
        if (HasAnyToken(code, {"pqxx::", "sw::redis::"}) &&
            Relative(entry.path()).find("/Private/") == std::string::npos)
        {
            vendorSourceOffenders.push_back(Relative(entry.path()));
        }
    }
    EXPECT_TRUE(vendorSourceOffenders.empty())
        << "Persistence vendor source escaped Private ownership: "
        << (vendorSourceOffenders.empty() ? "" : vendorSourceOffenders.front());
}

TEST(RuntimeBackendBoundaryTests, RmlUiAdapterStaysPrivate)
{
    const auto uiRoot =
        std::filesystem::path(SAGA_SOURCE_ROOT) / "Engine/Source/Runtime/UI";
    const auto privateAdapter = uiRoot / "Private/Backends/RmlUi";

    EXPECT_FALSE(std::filesystem::exists(
        uiRoot / "Public/SagaEngine/UI/Backends/RmlUiUiBackend.h"));
    EXPECT_TRUE(std::filesystem::is_regular_file(
        privateAdapter / "RmlUiUiBackend.h"));
    EXPECT_TRUE(std::filesystem::is_regular_file(
        privateAdapter / "RmlUiUiBackend.cpp"));
}

TEST(RuntimeBackendBoundaryTests, SemanticOperationAdmissionStaysRuntimeAndLanguageNeutral)
{
    const auto root = std::filesystem::path(SAGA_SOURCE_ROOT);
    const auto apiRoot = root /
        "Engine/Source/Runtime/Scripting/Public/SagaShared/Api";
    const auto admission = root /
        "Engine/Source/Runtime/Scripting/Private/SagaEngine/Scripting/OperationAdmission.cpp";
    ASSERT_TRUE(std::filesystem::is_directory(apiRoot));
    ASSERT_TRUE(std::filesystem::is_regular_file(admission));

    std::string semanticCode = StripCommentsAndLiterals(ReadText(admission));
    for (const auto& entry : std::filesystem::directory_iterator(apiRoot))
        if (entry.is_regular_file() && IsHeader(entry.path()))
            semanticCode += StripCommentsAndLiterals(ReadText(entry.path()));

    for (const auto* forbidden : {
             "Qt", "SagaEditor", "VisualBlocks", "Roslyn", "Microsoft.CodeAnalysis",
             ".sagaproj", "SagaPackage.lock", "PackageResolver", "BehaviorLanguageId",
             "productSurface"})
        EXPECT_EQ(semanticCode.find(forbidden), std::string::npos) << forbidden;
}
