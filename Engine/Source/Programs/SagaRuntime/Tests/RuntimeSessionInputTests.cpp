// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeSessionInputTests.cpp
/// @brief Runtime session tests for input profiles.

#include "RuntimeArtifactSession.h"
#include "RuntimeSessionOwnershipTestsSupport.h"
#include "RuntimeEvidenceSession.h"
#include "RuntimeFrameLoop.h"
#include "RuntimeFrameExecution.h"
#include "RuntimeGameplayResultWriter.h"
#include "RuntimePhysicsSession.h"
#include "RuntimePlayEvidence.h"
#include "RuntimeScriptContracts.h"
#include "RuntimeGameplaySession.h"
#include "RuntimeLaunchSession.h"
#include "RuntimeNetSession.h"
#include "RuntimeRenderSession.h"
#include "RuntimeScriptSession.h"
#include "RuntimeZoneInput.h"
#include "RuntimeInputBaseline.h"
#include <SagaEngine/ServerAuthority/Simulation/AuthoritativeMovementCore.h>
#include "RuntimeTriggerSession.h"

#include <SagaEngine/ECS/Components/LightComponents.h>
#include <SagaEngine/ECS/Components/TransformComponent.h>
#include <SagaEngine/Render/Backend/IRenderBackend.h>
#include <SagaRuntime/Play/RuntimePlayContracts.hpp>

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
using namespace RuntimeSessionOwnershipTestsSupport;

namespace
{
namespace
{
using ProfileOperation = RuntimeScriptInputPort::ProfileOp;
using ProfileStatus = RuntimeScriptInputPort::ProfileStatus;

} // namespace

TEST(RuntimeInputProfileTests, LocalZoneAcknowledgesRealFramesAndSavesAnEquivalentReplay)
{
    using namespace SagaEngine::Input;
    ScopedFiles files;
    const auto path = files.Root() / "session.sagainput";
    RuntimeScriptInputPort port({});
    ASSERT_TRUE(port.Configure(ProfileMap()));
    SagaRuntimeApp::RuntimeZoneInput zone(port);
    ASSERT_TRUE(zone.Start(path)) << zone.Error();
    RawInputFrame raw;
    raw.keys = {{KeyCode::Space, true}, {KeyCode::Space, false}, {KeyCode::W, true}};
    raw.frameTimestampUs = 1000;
    port.Poll(raw, false, "");
    ASSERT_TRUE(zone.Step(60)) << zone.Error();
    port.Poll({}, true, "");
    // Simulate a catch-up burst larger than the zone's future tick window.
    for (unsigned n = 0; n < 15; ++n) ASSERT_TRUE(zone.Step(60)) << zone.Error();
    ASSERT_TRUE(zone.Finish()) << zone.Error();
    EXPECT_EQ(zone.Acknowledged(), 16u);
    EXPECT_EQ(port.CommandStream(), nullptr);
    ASSERT_TRUE(port.ConnectInput({"Move", "", {{"Jump", kButtonJump}}}, 1, [](auto) { return true; }));
    InputReplay replay;
    ASSERT_EQ(replay.Load(path, *port.CommandStream(), 60), ReplayResult::Ok);
    ASSERT_EQ(replay.Commands().size(), 16u);
    EXPECT_EQ(replay.Commands()[0].buttons, kButtonJump);
    EXPECT_EQ(replay.Commands()[0].moveY, kFixedScale);
    for (const auto& command : replay.Commands().subspan(1))
    {
        EXPECT_EQ(command.buttons, 0u);
        EXPECT_EQ(command.moveY, 0);
    }
}

TEST(RuntimeInputProfileTests, LocalZoneReplayMatchesLiveAuthorityAndSurfacesDivergence)
{
    using namespace SagaEngine::Input;
    ScopedFiles files;
    const auto path = files.Root() / "walk.sagainput";
    RuntimeScriptInputPort port({});
    ASSERT_TRUE(port.Configure(ProfileMap()));
    SagaRuntimeApp::RuntimeZoneInput zone(port);
    ASSERT_TRUE(zone.Start(path)) << zone.Error();
    RawInputFrame raw;
    raw.keys = {{KeyCode::W, true}, {KeyCode::Space, true}, {KeyCode::Space, false}};
    port.Poll(raw, false, "");
    for (unsigned i = 0; i < 12; ++i) ASSERT_TRUE(zone.Step(60)) << zone.Error();
    ASSERT_TRUE(zone.Finish()) << zone.Error();
    const auto live = zone.Report();
    ASSERT_EQ(live.commands, 12u);
    ASSERT_EQ(live.hash.size(), 16u);
    EXPECT_NEAR(live.z, 1.2f, 0.00001f);
    EXPECT_EQ(live.clamped, 0u);
    ASSERT_TRUE(zone.Replay(path, live.hash)) << zone.Error();
    EXPECT_EQ(zone.Report().commands, live.commands);
    EXPECT_EQ(zone.Report().ticks, live.ticks);
    EXPECT_FLOAT_EQ(zone.Report().z, live.z);
    EXPECT_EQ(zone.Acknowledged(), 12u);
    EXPECT_EQ(port.CommandStream(), nullptr);

    auto wrong = live.hash;
    wrong.front() = wrong.front() == '0' ? '1' : '0';
    EXPECT_FALSE(zone.Replay(path, wrong));
    EXPECT_NE(zone.Error().find(live.hash), std::string::npos);
    EXPECT_NE(zone.Error().find(wrong), std::string::npos);
    EXPECT_EQ(port.CommandStream(), nullptr);
}

TEST(RuntimeInputProfileTests, LocalZoneReplayPreservesGapsAndDetectsDifferentPathsToSamePosition)
{
    using namespace SagaEngine::Input;
    ScopedFiles files;
    const auto path = files.Root() / "sparse.sagainput";
    const auto makeTape = [&](KeyCode first, KeyCode second, std::uint32_t start, std::uint32_t gap) {
        RuntimeScriptInputPort writer({});
        ASSERT_TRUE(writer.Configure(ProfileMap()));
        ASSERT_TRUE(writer.ConnectInput({"Move", "", {{"Jump", kButtonJump}}}, start, [](auto) { return true; }));
        ASSERT_TRUE(writer.StartInputRecording());
        RawInputFrame raw;
        raw.frameTimestampUs = start * 1000ull;
        raw.keys = {{first, true}};
        writer.Poll(raw, false, "");
        writer.StepNetworkInput(60);
        raw.frameTimestampUs += 10000;
        raw.keys = {{first, false}, {second, true}};
        writer.Poll(raw, false, "");
        writer.StepNetworkInput(60, start + gap);
        auto tape = writer.TakeInputRecording();
        ASSERT_TRUE(tape);
        ASSERT_EQ(tape->Save(path), ReplayResult::Ok);
    };

    RuntimeScriptInputPort reader({});
    ASSERT_TRUE(reader.Configure(ProfileMap()));
    SagaRuntimeApp::RuntimeZoneInput zone(reader);
    makeTape(KeyCode::W, KeyCode::S, 500, 9);
    ASSERT_TRUE(zone.Replay(path)) << zone.Error();
    EXPECT_EQ(zone.Report().commands, 2u);
    EXPECT_EQ(zone.Report().ticks, 10u);
    EXPECT_NEAR(zone.Report().z, 0.f, 0.00001f);
    const auto baseline = zone.Report().hash;
    makeTape(KeyCode::W, KeyCode::S, 900, 9);
    ASSERT_TRUE(zone.Replay(path, baseline)) << zone.Error();
    makeTape(KeyCode::S, KeyCode::W, 500, 9);
    ASSERT_TRUE(zone.Replay(path)) << zone.Error();
    EXPECT_NEAR(zone.Report().z, 0.f, 0.00001f);
    EXPECT_NE(zone.Report().hash, baseline);
    makeTape(KeyCode::W, KeyCode::S, 500, 1);
    ASSERT_TRUE(zone.Replay(path)) << zone.Error();
    EXPECT_NE(zone.Report().hash, baseline);
}

TEST(RuntimeInputProfileTests, LocalZoneRejectsBadCapturesBeforePlaybackAndKeepsOtherStreams)
{
    using namespace SagaEngine::Input;
    ScopedFiles files;
    RuntimeScriptInputPort port({});
    ASSERT_TRUE(port.Configure(ProfileMap()));
    SagaRuntimeApp::RuntimeZoneInput zone(port);
    const auto bad = files.Write("bad.sagainput", "truncated");
    EXPECT_FALSE(zone.Replay(bad));
    EXPECT_EQ(zone.Error(), ReplayMessage(ReplayResult::InvalidFormat));
    EXPECT_EQ(port.CommandStream(), nullptr);
    EXPECT_TRUE(zone.Report().hash.empty());
    ASSERT_TRUE(port.ConnectInput({"Move", "", {}}, 1, [](auto) { return true; }));
    ASSERT_TRUE(port.StartInputRecording());
    port.StepNetworkInput(60);
    const auto file = files.Root() / "other.sagainput";
    auto tape = port.TakeInputRecording();
    ASSERT_TRUE(tape);
    ASSERT_EQ(tape->Save(file), ReplayResult::Ok);
    const auto* existing = port.CommandStream();
    EXPECT_FALSE(zone.Replay(file));
    EXPECT_EQ(port.CommandStream(), existing);
    port.DisconnectInput();
    EXPECT_FALSE(zone.Replay(file));
    EXPECT_EQ(zone.Error(), ReplayMessage(ReplayResult::LayoutMismatch));
    EXPECT_EQ(zone.Acknowledged(), 0u);
    EXPECT_EQ(port.CommandStream(), nullptr);
    std::ofstream corrupt(file, std::ios::binary | std::ios::in | std::ios::out);
    corrupt.seekp(32);
    corrupt.put(0);
    corrupt.close();
    EXPECT_FALSE(zone.Replay(file));
    EXPECT_EQ(zone.Error(), ReplayMessage(ReplayResult::ChecksumMismatch));
}

TEST(RuntimeInputProfileTests, LocalZoneReplayOptionsRejectAmbiguousSourcesAndInvalidHashes)
{
    SagaRuntimeApp::RuntimeInputOptions options;
    EXPECT_TRUE(options.Validate(false).empty());
    options.replayMap = "map.json";
    EXPECT_FALSE(options.Validate(false).empty());
    options.replayMap.clear();
    options.expectedHash = "0000000000000000";
    EXPECT_FALSE(options.Validate(false).empty());
    options.replay = "walk.sagainput";
    EXPECT_TRUE(options.Validate(false).empty());
    EXPECT_FALSE(options.Validate(true).empty());
    options.recording = "output.sagainput";
    EXPECT_FALSE(options.Validate(false).empty());
    options.recording.clear();
    for (auto invalid : {"1234", "00112233445566778", "001122334455667g"})
    {
        options.expectedHash = invalid;
        EXPECT_FALSE(options.Validate(false).empty());
    }
}

TEST(RuntimeInputProfileTests, LocalZoneReplaysFourDirectionMapsWithoutAnAxisAction)
{
    using namespace SagaEngine::Input;
    ScopedFiles files;
    const auto file = files.Root() / "directions.sagainput";
    Play::RuntimeInputMapArtifact map;
    map.actions = {
        {"MoveForward", "Forward", "Gameplay", {{"Keyboard", "W", "W", "Keyboard W"}}},
        {"MoveBack", "Back", "Gameplay", {{"Keyboard", "S", "S", "Keyboard S"}}},
        {"MoveLeft", "Left", "Gameplay", {{"Keyboard", "A", "A", "Keyboard A"}}},
        {"MoveRight", "Right", "Gameplay", {{"Keyboard", "D", "D", "Keyboard D"}}}};
    RuntimeScriptInputPort port({});
    ASSERT_TRUE(port.Configure(map));
    SagaRuntimeApp::RuntimeZoneInput zone(port);
    ASSERT_TRUE(zone.Start(file)) << zone.Error();
    RawInputFrame raw;
    raw.keys = {{KeyCode::W, true}, {KeyCode::D, true}};
    port.Poll(raw, false, "");
    ASSERT_TRUE(zone.Step(60));
    EXPECT_EQ(zone.Acknowledged(), 0u);
    EXPECT_EQ(zone.Prediction().sequence, 1u);
    EXPECT_NEAR(zone.Prediction().x, .07071f, .00001f);
    EXPECT_NEAR(zone.Prediction().z, .07071f, .00001f);
    port.Poll({}, true, "");
    ASSERT_TRUE(zone.Step(60));
    ASSERT_TRUE(zone.Finish()) << zone.Error();
    EXPECT_NEAR(zone.Report().x, 0.07071f, 0.00001f);
    EXPECT_NEAR(zone.Report().z, 0.07071f, 0.00001f);
    EXPECT_EQ(zone.Prediction().confirmed, 2u);
    EXPECT_FLOAT_EQ(zone.Prediction().x, zone.Report().x);
    EXPECT_FLOAT_EQ(zone.Prediction().z, zone.Report().z);
    ASSERT_TRUE(zone.Replay(file, zone.Report().hash)) << zone.Error();
    EXPECT_EQ(zone.Prediction().confirmed, 2u);
    EXPECT_EQ(zone.Prediction().corrections, 0u);
    EXPECT_FLOAT_EQ(zone.Prediction().x, zone.Report().x);
    EXPECT_EQ(zone.Acknowledged(), 2u);
}

TEST(RuntimeInputProfileTests, LocalZoneRequiresKnownBindingsAndDoesNotOverwriteRecordings)
{
    ScopedFiles files;
    RuntimeScriptInputPort port({});
    SagaRuntimeApp::RuntimeZoneInput zone(port);
    EXPECT_FALSE(zone.Start());
    ASSERT_TRUE(port.Configure(ProfileMap()));
    const auto path = files.Write("existing.sagainput", "existing");
    EXPECT_FALSE(zone.Start(path));
    EXPECT_EQ(std::filesystem::file_size(path), 8u);
    EXPECT_EQ(port.CommandStream(), nullptr);
}

TEST(RuntimeInputProfileTests, TouchBindingsDriveZoneCommandsAndReplayWithoutMouseEmulation)
{
    using namespace SagaEngine::Input;
    Play::RuntimeInputMapArtifact map;
    map.actions = {
        {"Jump", "Jump", "Gameplay", {{"Touch", "Tap", "Tap", "Touch Tap"}}},
        {"Move", "Move", "Gameplay", {{"Touch", "Drag", "Drag", "Touch Drag", "", 0.f}}, "", true, "Axis2D"}};
    RuntimeScriptInputPort port({});
    ASSERT_TRUE(port.Configure(map));
    std::vector<InputCommand> sent;
    ASSERT_TRUE(port.ConnectInput({"Move", "", {{"Jump", kButtonJump}}}, 7, [&](auto frame) {
        InputCommand cmd{};
        if (InputCommandSerializer::Deserialize(frame.subspan(8), cmd) !=
            InputCommandSerializer::DeserializeResult::Ok) return false;
        sent.push_back(cmd);
        return true;
    }));
    ASSERT_TRUE(port.StartInputRecording());
    RawInputFrame raw;
    raw.touches = {{5, 0, TouchPhase::Down, .1f, .1f, 1, 50}, {5, 0, TouchPhase::Up, .1f, .1f, 0, 60}};
    raw.frameTimestampUs = 70;
    EXPECT_EQ(port.Poll(raw, false, "").PreferredDevice(), "Touch");
    port.StepNetworkInput(60);
    raw.touches = {{5, 1, TouchPhase::Down, .1f, .1f, 1, 90}, {5, 1, TouchPhase::Move, .4f, .1f, 1, 100}};
    raw.frameTimestampUs = 110;
    port.Poll(raw, false, "");
    port.StepNetworkInput(60);
    port.Poll({}, true, "");
    port.StepNetworkInput(60);
    ASSERT_EQ(sent.size(), 3u);
    EXPECT_EQ(sent[0].buttons, kButtonJump);
    EXPECT_EQ(sent[1].buttons, 0u);
    EXPECT_EQ(sent[1].moveX, kFixedScale);
    EXPECT_EQ(sent[2].moveX, 0);
    auto capture = port.TakeInputRecording();
    ASSERT_TRUE(capture);
    ASSERT_EQ(capture->Play(*port.CommandStream(), 60), ReplayResult::Ok);
    for (const auto& original : sent)
    {
        const auto next = capture->Next();
        ASSERT_TRUE(next);
        EXPECT_EQ(ZoneInputFrames::Encode(*next), ZoneInputFrames::Encode(original));
    }
}

TEST(RuntimeInputProfileTests, NetworkStreamFollowsRebindAndIgnoresCaptureFocusLossAndInjection)
{
    using namespace SagaEngine::Input;
    RuntimeScriptInputPort port({});
    ASSERT_TRUE(port.Configure(ProfileMap()));
    std::vector<InputCommand> sent;
    const auto send = [&](std::span<const std::uint8_t> frame) {
        InputCommand command{};
        if (InputCommandSerializer::Deserialize(frame.subspan(8), command) !=
            InputCommandSerializer::DeserializeResult::Ok) return false;
        sent.push_back(command);
        return true;
    };
    ASSERT_TRUE(port.ConnectInput({"Move", "", {{"QuickUse", kButtonInteract}}}, 20, send));
    ASSERT_EQ(port.Profile(ProfileOperation::Rebind, "Use", "Keyboard", "E", "R").status, ProfileStatus::Ok);
    RawInputFrame raw;
    raw.keys = {{KeyCode::R, true, false, {}, 100}, {KeyCode::R, false, false, {}, 200},
                {KeyCode::W, true, false, {}, 300}};
    raw.frameTimestampUs = 350;
    port.Poll(raw, false, "");
    port.StepNetworkInput(60);
    port.StepNetworkInput(60);
    ASSERT_EQ(sent.size(), 2u);
    EXPECT_EQ(sent[0].simulationTick, 20u);
    EXPECT_EQ(sent[0].clientTimeUs, 350u);
    EXPECT_TRUE(HasButton(sent[0], kButtonInteract));
    EXPECT_EQ(sent[1].buttons, 0u);
    EXPECT_EQ(sent[1].moveY, kFixedScale);
    port.Profile(ProfileOperation::BeginCapture, "Use", "Keyboard", "E");
    raw.keys = {{KeyCode::Q, true, false, {}, 400}};
    port.Poll(raw, false, "");
    port.StepNetworkInput(60);
    port.Poll({}, false, "Use");
    port.StepNetworkInput(60);
    port.Poll({}, true, "");
    port.StepNetworkInput(60);
    ASSERT_EQ(sent.size(), 5u);
    for (size_t n = 2; n < sent.size(); ++n)
    {
        EXPECT_EQ(sent[n].buttons, 0u);
        EXPECT_EQ(sent[n].moveY, 0);
    }
    EXPECT_TRUE(port.ReceiveInputAck(ZoneInputFrames::Acknowledge(5, 24)));
    EXPECT_EQ(port.CommandStream()->History().GetUnackedCount(), 0u);
    port.DisconnectInput();
    port.StepNetworkInput(60);
    EXPECT_EQ(sent.size(), 5u);
    sent.clear();
    ASSERT_TRUE(port.ConnectInput({"Move", "", {}}, 100, send, 64));
    for (int i = 0; i < 60; ++i) port.StepNetworkInput(60);
    ASSERT_EQ(sent.size(), 64u);
    EXPECT_EQ(sent.back().simulationTick, 163u);
}

TEST(RuntimeInputProfileTests, RecordsResolvedZoneTicksAcrossRebindResamplingAndSendRetries)
{
    using namespace SagaEngine::Input;
    RuntimeScriptInputPort port({});
    ASSERT_TRUE(port.Configure(ProfileMap()));
    ASSERT_FALSE(port.StartInputRecording());
    std::vector<ZoneInputFrames::Command> sent;
    bool blocked = true;
    ASSERT_TRUE(port.ConnectInput({"Move", "", {{"QuickUse", kButtonInteract}}}, 90,
        [&](std::span<const uint8_t> frame) {
            if (blocked || frame.size() != ZoneInputFrames::Command{}.size()) return false;
            sent.emplace_back();
            std::copy(frame.begin(), frame.end(), sent.back().begin());
            return true;
        }, 64));
    ASSERT_TRUE(port.StartInputRecording());
    EXPECT_FALSE(port.StartInputRecording());
    ASSERT_EQ(port.Profile(ProfileOperation::Rebind, "Use", "Keyboard", "E", "R").status, ProfileStatus::Ok);
    RawInputFrame raw;
    raw.keys = {{KeyCode::R, true, false, {}, 100}, {KeyCode::R, false, false, {}, 200},
                {KeyCode::W, true, false, {}, 300}};
    raw.frameTimestampUs = 400;
    port.Poll(raw, false, "");
    port.StepNetworkInput(60);
    ASSERT_TRUE(sent.empty());
    ASSERT_EQ(port.Recording()->Commands().size(), 1u);
    blocked = false;
    port.Poll({}, true, "");
    for (int i = 1; i < 60; ++i) port.StepNetworkInput(60);
    ASSERT_EQ(sent.size(), 64u);
    ASSERT_TRUE(port.ReceiveInputAck(ZoneInputFrames::Acknowledge(64, 153)));
    auto recording = port.TakeInputRecording();
    ASSERT_TRUE(recording);
    EXPECT_FALSE(port.Recording());
    ASSERT_EQ(recording->Commands().size(), sent.size());
    EXPECT_TRUE(HasButton(recording->Commands().front(), kButtonInteract));
    EXPECT_EQ(recording->Commands().front().moveY, kFixedScale);
    EXPECT_EQ(recording->Commands()[1].moveY, 0);
    ASSERT_EQ(recording->Play(*port.CommandStream(), 64), ReplayResult::Ok);
    port.DisconnectInput();
    for (const auto& frame : sent)
    {
        const auto command = recording->Next();
        ASSERT_TRUE(command);
        EXPECT_EQ(ZoneInputFrames::Encode(*command), frame);
    }
    EXPECT_EQ(recording->Mode(), ReplayMode::Finished);
}

TEST(RuntimeInputProfileTests, ReloadsActiveProfileAndRestoresAuthoredLabelsBySlot)
{
    using Op = ProfileOperation;
    ScopedFiles files;
    const auto file = files.Root() / "nested" / "profiles.json";
    auto map = ProfileMap();
    RuntimeScriptInputPort port({});
    ASSERT_TRUE(port.Configure(map, file));
    ASSERT_EQ(port.Profile(Op::Select, {}, {}, {}, "Player 2").status, ProfileStatus::Ok);
    ASSERT_EQ(port.Profile(Op::Rebind, "Use", "Keyboard", "E", "Q").status, ProfileStatus::Ok);
    EXPECT_EQ(port.EffectiveMap().actions.front().bindings.front().displayLabel, "Q");
    EXPECT_EQ(map.actions.front().bindings.front().displayLabel, "Use E");
    ASSERT_EQ(port.Profile(Op::Rebind, "Use", "Keyboard", "E", "R").status, ProfileStatus::Ok);
    ASSERT_EQ(port.Profile(Op::Rebind, "Move", "Keyboard", "W", "Z").status, ProfileStatus::Ok);
    std::swap(map.actions[2].bindings[0], map.actions[2].bindings[1]);
    RuntimeScriptInputPort loaded({});
    ASSERT_TRUE(loaded.Configure(map, file));
    EXPECT_EQ(loaded.Profile(Op::Active).value, "Player 2");
    EXPECT_EQ(loaded.Profile(Op::Binding, "Use", "Keyboard", "E").value, "R");
    EXPECT_EQ(loaded.EffectiveMap().actions[2].bindings[1].control, "Z");
    EXPECT_EQ(loaded.Profile(Op::Select, {}, {}, {}, "Default").status, ProfileStatus::Ok);
    EXPECT_EQ(loaded.Profile(Op::Binding, "Use", "Keyboard", "E").value, "E");
    EXPECT_EQ(loaded.Profile(Op::Select, {}, {}, {}, "Player 2").status, ProfileStatus::Ok);
    EXPECT_EQ(loaded.Profile(Op::ResetBinding, "Use", "Keyboard", "E").status, ProfileStatus::Ok);
    EXPECT_EQ(loaded.EffectiveMap().actions.front().bindings.front().displayLabel, "Use E");
    EXPECT_EQ(loaded.Profile(Op::Binding, "Move", "Keyboard", "W").value, "Z");
    EXPECT_EQ(loaded.Profile(Op::ResetProfile).status, ProfileStatus::Ok);
    ASSERT_TRUE(port.Configure(map, file));
    EXPECT_EQ(port.Profile(Op::Binding, "Move", "Keyboard", "W").value, "W");
}

TEST(RuntimeInputProfileTests, RejectsConflictsAndBadSlotsWithoutPublishingOrSaving)
{
    using Op = ProfileOperation;
    ScopedFiles files;
    const auto file = files.Root() / "profiles.json";
    RuntimeScriptInputPort port({});
    ASSERT_TRUE(port.Configure(ProfileMap(), file));
    const auto revision = port.BindingRevision();
    EXPECT_EQ(port.Profile(Op::Select, {}, {}, {}, "../game").status, ProfileStatus::InvalidProfile);
    EXPECT_EQ(port.Profile(Op::Rebind, "QuickUse", "Keyboard", "E", "R").status, ProfileStatus::UnknownBinding);
    EXPECT_EQ(port.Profile(Op::Rebind, "Use", "Keyboard", "E", "Space").status, ProfileStatus::Conflict);
    EXPECT_EQ(port.Profile(Op::Rebind, "Use", "Keyboard", "E", "W").status, ProfileStatus::Conflict);
    EXPECT_EQ(port.Profile(Op::Rebind, "Move", "Keyboard", "W", "S").status, ProfileStatus::Conflict);
    EXPECT_EQ(port.Profile(Op::Rebind, "Use", "Keyboard", "E", "South").status, ProfileStatus::InvalidControl);
    EXPECT_EQ(port.Profile(Op::Rebind, "Throttle", "Gamepad", "RightTrigger", "LeftX").status,
              ProfileStatus::InvalidControl);
    EXPECT_EQ(port.BindingRevision(), revision);
    EXPECT_FALSE(std::filesystem::exists(file));
    EXPECT_EQ(port.Profile(Op::Binding, "Use", "Keyboard", "E").value, "E");
}

TEST(RuntimeInputProfileTests, HeldControlsDoNotTransferOrCompleteOldInteractions)
{
    using namespace SagaEngine::Input;
    using Op = ProfileOperation;
    RuntimeScriptInputPort port({});
    ASSERT_TRUE(port.Configure(ProfileMap()));
    RawInputFrame raw;
    raw.keys = {{KeyCode::E, true, false, {}, 1000}, {KeyCode::R, true, false, {}, 2000}};
    const auto& current = port.Poll(raw, false, "");
    ASSERT_TRUE(current.Held().contains("Use"));
    ASSERT_EQ(port.Profile(Op::Rebind, "Use", "Keyboard", "E", "R").status, ProfileStatus::Ok);
    EXPECT_TRUE(current.Held().contains("Use"));
    const auto& next = port.Poll({}, false, "");
    EXPECT_TRUE(next.Released().contains("Use"));
    EXPECT_TRUE(next.Presses().empty());
    EXPECT_TRUE(next.Held().empty());
    raw.keys = {{KeyCode::R, false, false, {}, 3000}, {KeyCode::E, false, false, {}, 4000}};
    EXPECT_TRUE(port.Poll(raw, false, "").Presses().empty());
    raw.keys = {{KeyCode::R, true, false, {}, 5000}, {KeyCode::R, false, false, {}, 6000}};
    EXPECT_EQ(port.Poll(raw, false, "").Presses(), (std::vector<std::string>{"Use", "QuickUse"}));
}

TEST(RuntimeInputProfileTests, CaptureConsumesTheFrameAndWaitsForRelease)
{
    using namespace SagaEngine::Input;
    using Op = ProfileOperation;
    RuntimeScriptInputPort port({});
    ASSERT_TRUE(port.Configure(ProfileMap()));
    ASSERT_EQ(port.Profile(Op::BeginCapture, "Use", "Keyboard", "E").status, ProfileStatus::Waiting);
    EXPECT_EQ(port.Profile(Op::Select, {}, {}, {}, "B").status, ProfileStatus::Busy);
    RawInputFrame raw;
    raw.keys = {{KeyCode::Q, true, true, {}, 1000}};
    raw.mouseButtons = {{MouseButton::Left, true, 0, 0, 1, 2000}};
    EXPECT_TRUE(port.Poll(raw, false, "Jump").Presses().empty());
    EXPECT_EQ(port.Profile(Op::Status).status, ProfileStatus::Waiting);
    raw.Clear();
    raw.keys = {{KeyCode::R, true, false, {}, 3000}, {KeyCode::Space, true, false, {}, 4000}};
    EXPECT_TRUE(port.Poll(raw, false, "").Presses().empty());
    EXPECT_EQ(port.Profile(Op::Status).status, ProfileStatus::Ok);
    EXPECT_EQ(port.Profile(Op::Binding, "Use", "Keyboard", "E").value, "R");
    EXPECT_TRUE(port.Poll({}, false, "").Held().empty());
    raw.keys = {{KeyCode::R, false, false, {}, 5000}, {KeyCode::R, true, false, {}, 6000}};
    EXPECT_EQ(port.Poll(raw, false, "").Presses(), std::vector<std::string>{"Use"});
    ASSERT_EQ(port.Profile(Op::BeginCapture, "Jump", "Keyboard", "Space").status, ProfileStatus::Waiting);
    raw.keys = {{KeyCode::Escape, true, false, {}, 7000}};
    EXPECT_TRUE(port.Poll(raw, false, "").Presses().empty());
    EXPECT_EQ(port.Profile(Op::Status).status, ProfileStatus::Cancelled);
    port.Profile(Op::BeginCapture, "Jump", "Keyboard", "Space");
    port.Poll({}, true, "");
    EXPECT_EQ(port.Profile(Op::Status).status, ProfileStatus::Cancelled);
}

TEST(RuntimeInputProfileTests, MouseAndPadCaptureAndAnalogProcessing)
{
    using namespace SagaEngine::Input;
    using Op = ProfileOperation;
    RuntimeScriptInputPort port({});
    ASSERT_TRUE(port.Configure(ProfileMap()));
    RawInputFrame raw;
    port.Profile(Op::BeginCapture, "Use", "Mouse", "Left");
    raw.mouseButtons = {{MouseButton::Right, true, 0, 0, 1, 1}};
    port.Poll(raw, false, "");
    EXPECT_EQ(port.Profile(Op::Binding, "Use", "Mouse", "Left").value, "Right");
    port.Profile(Op::BeginCapture, "Use", "Gamepad", "South");
    raw.Clear();
    raw.gamepadButtons = {{7, GamepadButton::West, true, 2}};
    port.Poll(raw, false, "");
    EXPECT_EQ(port.Profile(Op::Binding, "Use", "Gamepad", "South").value, "West");
    EXPECT_EQ(port.Profile(Op::BeginCapture, "Move", "Gamepad", "LeftStick").status,
              ProfileStatus::InvalidControl);
    ASSERT_EQ(port.Profile(Op::Rebind, "Move", "Gamepad", "LeftStick", "RightStick").status,
              ProfileStatus::Ok);
    raw.Clear();
    raw.gamepadAxes = {{7, GamepadAxis::LeftX, 1.f, 3}, {7, GamepadAxis::RightX, 0.625f, 4}};
    const auto value = port.Poll(raw, false, "").Axis("Move");
    ASSERT_TRUE(value);
    EXPECT_FLOAT_EQ(value->x, 0.5f);
}

TEST(RuntimeInputProfileTests, PreservesActiveExclusiveContextAcrossEdits)
{
    using Op = ProfileOperation;
    using Context = RuntimeScriptInputPort::Operation;
    RuntimeScriptInputPort port({}, {{"game", {{"Menu", {Context::Push, Context::Pop}}}}});
    ASSERT_TRUE(port.Configure(ProfileMap()));
    SagaEngine::Scripting::ScriptStateContext caller{};
    caller.behaviorId = "game";
    ASSERT_TRUE(port.Context(caller, "Menu", Context::Push).value);
    ASSERT_EQ(port.Profile(Op::Rebind, "Use", "Keyboard", "E", "Q").status, ProfileStatus::Ok);
    EXPECT_EQ(port.Poll({}, false, "Use").Presses(), std::vector<std::string>{"Confirm"});
    ASSERT_TRUE(port.Context(caller, "Menu", Context::Pop).value);
    EXPECT_EQ(port.Poll({}, false, "Use").Presses(), (std::vector<std::string>{"Use", "QuickUse"}));
}

TEST(RuntimeInputProfileTests, CaptureSeesPhysicalKeysWhenUiFiltersGameplay)
{
    using namespace SagaEngine::Input;
    using Op = ProfileOperation;
    RuntimeScriptInputPort port({});
    ASSERT_TRUE(port.Configure(ProfileMap()));
    port.Profile(Op::BeginCapture, "Use", "Keyboard", "E");
    ASSERT_TRUE(port.Capturing());
    RawInputFrame raw;
    raw.keys = {{KeyCode::Space, true, false, {}, 100}};
    EXPECT_TRUE(port.Poll({}, false, "", &raw).Presses().empty());
    EXPECT_FALSE(port.Capturing());
    EXPECT_EQ(port.Profile(Op::Status).status, ProfileStatus::Conflict);
    EXPECT_EQ(port.Profile(Op::Binding, "Use", "Keyboard", "E").value, "E");
    port.Profile(Op::BeginCapture, "Use", "Keyboard", "E");
    raw.keys = {{KeyCode::Z, true, false, {}, 200}};
    EXPECT_TRUE(port.Poll({}, false, "", &raw).Presses().empty());
    EXPECT_EQ(port.Profile(Op::Binding, "Use", "Keyboard", "E").value, "Z");
    EXPECT_TRUE(port.Poll({}, false, "").Held().empty());
}

TEST(RuntimeInputProfileTests, StaleSessionCannotOverwriteNewerSettings)
{
    using Op = ProfileOperation;
    ScopedFiles files;
    const auto file = files.Root() / "shared.json";
    RuntimeScriptInputPort first({}), second({});
    ASSERT_TRUE(first.Configure(ProfileMap(), file));
    ASSERT_TRUE(second.Configure(ProfileMap(), file));
    ASSERT_EQ(first.Profile(Op::Rebind, "Use", "Keyboard", "E", "Q").status, ProfileStatus::Ok);
    EXPECT_EQ(second.Profile(Op::Rebind, "Use", "Keyboard", "E", "R").status, ProfileStatus::StorageError);
    EXPECT_EQ(second.Profile(Op::Binding, "Use", "Keyboard", "E").value, "E");
    ASSERT_TRUE(second.Configure(ProfileMap(), file));
    EXPECT_EQ(second.Profile(Op::Binding, "Use", "Keyboard", "E").value, "Q");
}

TEST(RuntimeInputProfileTests, DamagedFilesAndWriteFailuresKeepAuthoredMap)
{
    using Op = ProfileOperation;
    ScopedFiles files;
    RuntimeScriptInputPort port({});
    for (const std::string bytes : {"{", R"({"version":99,"profiles":{},"active":"Default"})",
        R"({"version":1,"active":"Default","profiles":{"Default":[{"action":"Use","device":"Keyboard","original":"E","control":"Space"}]}})"})
    {
        auto file = files.Write("bad.json", bytes);
        ASSERT_TRUE(port.Configure(ProfileMap(), file));
        EXPECT_EQ(port.Profile(Op::Status).status, ProfileStatus::StorageError);
        EXPECT_EQ(port.Profile(Op::ResetProfile).status, ProfileStatus::StorageError);
        EXPECT_EQ(RuntimeLaunchSession::ReadFile(file), bytes);
        EXPECT_EQ(port.Profile(Op::Binding, "Use", "Keyboard", "E").value, "E");
    }
    const auto parent = files.Root() / "blocked";
    ASSERT_TRUE(port.Configure(ProfileMap(), parent / "profiles.json"));
    files.Write("blocked", "ordinary file");
    EXPECT_EQ(port.Profile(Op::Rebind, "Use", "Keyboard", "E", "R").status, ProfileStatus::StorageError);
    EXPECT_EQ(port.Profile(Op::Binding, "Use", "Keyboard", "E").value, "E");
}

} // namespace
