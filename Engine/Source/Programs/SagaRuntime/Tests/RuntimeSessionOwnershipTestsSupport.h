// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeSessionOwnershipTestsSupport.h
/// @brief The fixtures and helpers the tests split out of RuntimeSessionOwnershipTests.cpp share.

#pragma once

#include "RuntimeArtifactSession.h"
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

namespace RuntimeSessionOwnershipTestsSupport
{
namespace Play = SagaRuntime::Play;

using SagaRuntimeApp::RuntimeLaunchSession;

using SagaRuntimeApp::RuntimeScriptInputPort;
using SagaRuntimeApp::RuntimeWorld;

class ScopedFiles final
{
public:
    ScopedFiles()
        : root_(std::filesystem::current_path() / "runtime-session-ownership-tests")
    {
        std::error_code error;
        std::filesystem::remove_all(root_, error);
        std::filesystem::create_directories(root_, error);
    }

    ~ScopedFiles()
    {
        std::error_code error;
        std::filesystem::remove_all(root_, error);
    }

    const std::filesystem::path& Root() const noexcept { return root_; }

    std::filesystem::path Write(std::string_view name, std::string_view bytes) const
    {
        const auto path = root_ / name;
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        return path;
    }

private:
    std::filesystem::path root_;
};

namespace
{

inline Play::RuntimeInputMapArtifact ProfileMap()
{
    Play::RuntimeInputMapArtifact map;
    map.contexts = {{"Menu", 50, false, true}};
    map.actions = {
        {"Use", "Use", "Gameplay", {{"Keyboard", "E", "Use E", "Keyboard E"},
            {"Gamepad", "South", "A", "Gamepad South"}, {"Mouse", "Left", "LMB", "Mouse Left"}}},
        {"Jump", "Jump", "Gameplay", {{"Keyboard", "Space", "Space", "Keyboard Space"}}},
        {"Move", "Move", "Gameplay", {{"Keyboard", "W", "W", "Keyboard W", "PositiveY"},
            {"Keyboard", "S", "S", "Keyboard S", "NegativeY"},
            {"Gamepad", "LeftStick", "LS", "Gamepad LeftStick", "", 0.25f}}, "", true, "Axis2D"},
        {"Throttle", "Throttle", "Gameplay", {{"Gamepad", "RightTrigger", "RT", "Gamepad RT"}}, "", true, "Axis1D"},
        {"Confirm", "Confirm", "Gameplay", {{"Keyboard", "Q", "Q", "Keyboard Q"}}, "Menu"}};
    map.interactions = {{"QuickUse", "Tap", {"Use"}, 200}, {"LongUse", "Hold", {"Use"}, 200}};
    return map;
}

} // namespace

} // namespace RuntimeSessionOwnershipTestsSupport
