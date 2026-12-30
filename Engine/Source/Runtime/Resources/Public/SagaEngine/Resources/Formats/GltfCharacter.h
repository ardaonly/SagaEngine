// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Render/Assets/SkinnedModel.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace SagaEngine::Resources
{
/// Read one glTF 2.0 skin, its triangle primitives and skeletal TRS clips.
/// Accepts GLB or JSON with one embedded data buffer (32 MiB file limit).
/// Never opens a URI. The skin index addresses the file's skins array.
/// Each unique mesh is read once in active-scene order, then primitive order.
/// Up to four influences per vertex. Only LINEAR and STEP tracks targeting
/// joints or their ancestors are included. Morph weights are outside this API.
/// Geometry stays in bind space. Joint transforms include the ancestors
/// up to the scene root, so do not apply the mesh node transform again.
/// The caller assigns mesh/material IDs. Failure publishes no partial model.
[[nodiscard]] std::optional<Render::SkinnedModel>
ImportGltfCharacter(const std::vector<std::uint8_t>& bytes, std::string& problem,
                    std::uint32_t skinIndex = 0);
} // namespace SagaEngine::Resources
