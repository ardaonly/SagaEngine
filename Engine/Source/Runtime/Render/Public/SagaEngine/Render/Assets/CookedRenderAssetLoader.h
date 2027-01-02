// SPDX-License-Identifier: MPL-2.0
/// @file CookedRenderAssetLoader.h
/// @brief Vendor-neutral loaders for schema-version-1 cooked mesh and material artifacts.

#pragma once

#include "SagaEngine/Render/Materials/Material.h"
#include "SagaEngine/Render/Materials/MeshAsset.h"
#include "SagaEngine/Resources/Formats/CharacterModel.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace SagaEngine::Render
{

namespace Backend
{
class IRenderBackend;
}

struct CookedRenderArtifactDiagnostic
{
    std::string diagnosticId;
    std::string message;
};

struct CookedMeshLoadResult
{
    MeshAsset asset{};
    std::vector<CookedRenderArtifactDiagnostic> diagnostics;

    [[nodiscard]] bool Succeeded() const noexcept { return diagnostics.empty(); }
};

struct CookedMaterialLoadResult
{
    MaterialRuntime material{};
    std::uint32_t albedoWidth = 0;
    std::uint32_t albedoHeight = 0;
    std::vector<std::uint8_t> albedoRgba;

    /// Upload once before CreateMaterial. The scene owns texture handles
    /// until all materials using them (including selection variants) are gone.
    [[nodiscard]] bool UploadAlbedo(Backend::IRenderBackend& backend,
                                    std::vector<TextureHandle>& owned);
    std::vector<CookedRenderArtifactDiagnostic> diagnostics;

    [[nodiscard]] bool Succeeded() const noexcept { return diagnostics.empty(); }
};

struct CookedRigLoadResult
{
    std::string artifactId;
    std::string contentHash;
    Resources::CharacterRig rig;
    std::vector<CookedRenderArtifactDiagnostic> diagnostics;

    [[nodiscard]] bool Succeeded() const noexcept { return diagnostics.empty(); }
};

/// The joints and animations of a character, from its animation.rig artifact.
[[nodiscard]] CookedRigLoadResult LoadCookedRigArtifact(
    const std::filesystem::path& artifactPath, std::string_view bytes = {});

/// A mesh that carries joint weights keeps them in its vertices; drawn without
/// joint matrices it shows the model as it was imported.
[[nodiscard]] CookedMeshLoadResult LoadCookedMeshArtifact(
    const std::filesystem::path& artifactPath, std::string_view bytes = {});

/// Surface values a renderer.solid material gets when its payload leaves
/// out `metallic` or `roughness`.
inline constexpr float kSolidDefaultMetallic = 0.0f;
inline constexpr float kSolidDefaultRoughness = 0.5f;

/// renderer.solid payloads carry an RGBA `baseColor` and may carry
/// `metallic` and `roughness`, each a number from 0 to 1. The material is
/// shaded with OpaqueShadingModel::LitPBR. A model may carry an sRGB
/// albedo image, uploaded by the host before creating its material.
[[nodiscard]] CookedMaterialLoadResult LoadCookedMaterialArtifact(
    const std::filesystem::path& artifactPath,
    ShaderTemplateHandle solidShaderHandle, std::string_view bytes = {});

} // namespace SagaEngine::Render
