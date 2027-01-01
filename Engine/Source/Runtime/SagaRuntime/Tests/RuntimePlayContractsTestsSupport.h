// SPDX-License-Identifier: MPL-2.0
/// @file RuntimePlayContractsTestsSupport.h
/// @brief The fixtures and helpers the tests split out of RuntimePlayContractsTests.cpp share.

#pragma once

#include "SagaRuntime/Play/RuntimePlayContracts.hpp"
#include "SagaRuntime/Play/ExportRunPaths.hpp"
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <chrono>
#include <algorithm>
#include <fstream>
#include <iterator>

namespace RuntimePlayContractsTestsSupport
{
using namespace SagaRuntime::Play;

using Json = nlohmann::json;

inline std::filesystem::path Temporary(std::string_view name)
{
    return std::filesystem::temp_directory_path() /
        ("saga-runtime-play-" + std::string(name) + "-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()));
}

inline void Write(const std::filesystem::path& path, const std::string& bytes)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

inline std::string ArtifactBytes(std::string_view id, std::string_view type, Json payload)
{
    const auto payloadBytes = payload.dump(2) + "\n";
    Json artifact = {
        {"artifactId", id}, {"artifactType", type},
        {"contentHash", Sha256Bytes(payloadBytes)},
        {"cooker", {{"name", "sagapack"}, {"version", "0.0.11"}}},
        {"dependencies", Json::array()}, {"payload", std::move(payload)},
        {"provenance", nullptr}, {"schemaVersion", 1},
        {"sourceHash", "sha256:" + std::string(64, '1')},
    };
    return artifact.dump(2) + "\n";
}

inline Json ScenePayload()
{
    return {
        {"entities", Json::array({
            {{"components", Json::array({
                {{"position", {0, 0, 0}}, {"rotation", {0, 0, 0, 1}},
                 {"scale", {1, 1, 1}}, {"type", "Transform"}},
                {{"behaviorTypeId", "Game.Door"}, {"instanceConfiguration", Json::object()},
                 {"requiredCapabilities", {"World.Transform.ReadWrite"}},
                 {"scriptArtifactLogicalId", "scripts.assembly"}, {"type", "ScriptBehavior"}},
                {{"behaviorTypeId", "Game.Door"}, {"inputActionId", "Interact"},
                 {"namedActionId", "Interact"}, {"type", "ScriptActionBinding"}},
            })}, {"entityId", "door"}, {"name", "Door"}, {"parentEntityId", nullptr}},
        })},
        {"sceneId", "game.scene"},
    };
}

} // namespace RuntimePlayContractsTestsSupport
