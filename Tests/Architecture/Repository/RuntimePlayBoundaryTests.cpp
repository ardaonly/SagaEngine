// SPDX-License-Identifier: MPL-2.0
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace
{
std::string ReadText(const std::filesystem::path& path)
{
    std::ifstream input(path);
    std::ostringstream buffer;
    buffer << input.rdbuf();
    return buffer.str();
}
} // namespace

TEST(CMakeTargetBoundaryTests, RuntimeStatePolicyComesFromVersionedScriptEvidence)
{
    const auto root = std::filesystem::path(SAGA_SOURCE_ROOT);
    const auto stateStore = ReadText(root / "Engine/Source/Programs/SagaRuntime/Private/RuntimeStateStore.cpp"),
        frameLoop = ReadText(root /
        "Engine/Source/Programs/SagaRuntime/Private/RuntimeFrameLoop.cpp");
    const auto worker = ReadText(root / "Tools/SagaScript/src/ProjectWorker.cs"),
        artifacts = ReadText(root / "Tools/SagaScript/src/ProjectWorkerArtifactBuilder.cs");
    const auto verifiedHost = ReadText(root / "Engine/Source/Runtime/Scripting/Private/"
        "SagaEngine/Scripting/CSharpScriptHostVerifiedGeneration.cpp");
    const auto contracts = ReadText(root /
        "Engine/Source/Programs/SagaRuntime/Private/RuntimeScriptContracts.cpp");
    for (const auto* production : {&stateStore, &frameLoop, &contracts, &worker})
        EXPECT_EQ(production->find("door.target-open"), std::string::npos);
    EXPECT_NE(stateStore.find("boolWrites_"), std::string::npos);
    EXPECT_NE(worker.find("SymbolEqualityComparer.Default"), std::string::npos);
    EXPECT_NE(worker.find("StateKeyNotConstant"), std::string::npos);
    EXPECT_NE(artifacts.find("behavior_manifest_v4.json"), std::string::npos);
    EXPECT_NE(artifacts.find("schemaVersion = 4"), std::string::npos);
    EXPECT_NE(verifiedHost.find("readJson(request.behaviorManifest, behaviors, -1)"), std::string::npos);
    EXPECT_NE(verifiedHost.find("behaviors.value(\"schemaVersion\", -1) != 4"),
              std::string::npos);
    EXPECT_NE(verifiedHost.find("configurationAccesses"), std::string::npos);
    EXPECT_NE(verifiedHost.find("inputAccesses"), std::string::npos);
    EXPECT_NE(verifiedHost.find("runtimeRequests"), std::string::npos);
    EXPECT_NE(verifiedHost.find("stateAccesses"), std::string::npos);
}

TEST(CMakeTargetBoundaryTests, VerifiedStylesheetIsRuntimeRenderAuthority)
{
    const auto root = std::filesystem::path(SAGA_SOURCE_ROOT);
    const auto rml = ReadText(root / "Samples/StarterArena/Content/UI/HUD/interaction-prompt.rml"),
        packager = ReadText(root / "Tools/SagaPackager/src/UiContentCompiler.cs"),
        templates = ReadText(root / "Tools/SagaPackager/src/UiTemplates.cs");
    const auto session = ReadText(root / "Engine/Source/Programs/SagaRuntime/"
        "Private/RuntimeUiSession.cpp"), backend = ReadText(root / "Engine/Source/Runtime/UI/"
        "Private/Backends/RmlUi/RmlUiUiBackend.cpp");
    EXPECT_NE(rml.find("<link type=\"text/rcss\" "
        "href=\"interaction-prompt.rcss\"/>"), std::string::npos);
    EXPECT_EQ(rml.find("<style>"), std::string::npos);
    EXPECT_NE(templates.find("InlineStyleForbidden"), std::string::npos);
    EXPECT_NE(templates.find("StylesheetUnreferenced"), std::string::npos);
    EXPECT_NE(packager.find("/resources/{resource.ProjectRelativePath}"), std::string::npos);
    EXPECT_NE(session.find("ui.stylesheets"), std::string::npos);
    EXPECT_NE(session.find("verifiedResourcePaths"), std::string::npos);
    EXPECT_NE(backend.find("verified_.contains"), std::string::npos);
}

TEST(CMakeTargetBoundaryTests, PlayIsVerifyOnlyLifetimeSafeAndRuntimeUsesWorkerManifests)
{
    const auto root = std::filesystem::path(SAGA_SOURCE_ROOT);
    const auto coordinator = ReadText(root /
        "Engine/Source/Editor/EditorAuthoring/Private/SagaEditor/Scripting/ScriptAnalysisCoordinator.cpp");
    const auto controller = ReadText(root /
        "Engine/Source/Editor/EditorAuthoring/Private/SagaEditor/Play/RuntimeProcessController.cpp");
    const auto runtimeHost = ReadText(root /
        "Engine/Source/Programs/SagaRuntime/Private/RuntimeHost.cpp");
    const auto frameLoop = ReadText(root /
        "Engine/Source/Programs/SagaRuntime/Private/RuntimeFrameLoop.cpp");
    EXPECT_NE(coordinator.find("\"lock-verify\""), std::string::npos);
    EXPECT_EQ(coordinator.find("{\"resolve\""), std::string::npos);
    EXPECT_EQ(controller.find("&workspace"), std::string::npos);
    EXPECT_NE(controller.find("Play.Runtime.ResultMissing"), std::string::npos);
    EXPECT_NE(controller.find("ParseRuntimeResultV1"), std::string::npos);
    EXPECT_NE(controller.find("ParseRuntimeStartupReadyV1"), std::string::npos);
    EXPECT_NE(controller.find("RuntimePlayState::Starting"), std::string::npos);
    EXPECT_NE(controller.find("userStopRequested"), std::string::npos);
    EXPECT_NE(controller.find("Play.Runtime.RuntimeTimeout"), std::string::npos);
    EXPECT_NE(controller.find("Play.Runtime.ReportedFailure"), std::string::npos);
    EXPECT_NE(controller.find("removeStale(prepared.resultPath)"), std::string::npos);
    EXPECT_EQ(runtimeHost.find("script_artifacts.json"), std::string::npos);
    EXPECT_EQ(runtimeHost.find("script_capabilities.json"), std::string::npos);
    const auto runtime = root / "Engine/Source/Programs/SagaRuntime/Private";
    const auto launch = ReadText(runtime / "RuntimeLaunchSession.cpp");
    const auto scripts = ReadText(runtime / "RuntimeScriptSession.cpp");
    EXPECT_NE(scripts.find("LoadVerifiedGeneration"), std::string::npos);
    EXPECT_NE(launch.find("startupReadyPath"), std::string::npos);
    EXPECT_NE(launch.find("RuntimeLaunchSession::PublishReady"), std::string::npos);
    for (const auto* adapter : {"RuntimeHeadlessLoop.cpp", "RuntimeGraphicalLoop.cpp"})
        EXPECT_NE(ReadText(runtime / adapter).find("RuntimeLaunchSession::PublishReady"),
                  std::string::npos) << adapter;
    EXPECT_EQ(frameLoop.find("LoadVerifiedGeneration"), std::string::npos);
    EXPECT_EQ(frameLoop.find("startupReadyPath"), std::string::npos);
}
