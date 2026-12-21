// SPDX-License-Identifier: MPL-2.0
/// @file GltfMeshImporter.h
/// @brief Shared static geometry reader for mesh streaming and project import.

#pragma once

#include "SagaEngine/Render/Materials/MeshAsset.h"
#include "SagaEngine/Resources/Formats/StaticModel.h"

#include <cstdint>
#include <string>
#include <vector>

namespace SagaEngine::Resources {

// ─── Import result ─────────────────────────────────────────────────────────

/// Outcome of a glTF import.  Carries the populated `MeshAsset` on
/// success and a diagnostic string on failure.
struct GltfImportResult
{
    bool        success = false;
    Render::MeshAsset mesh;
    std::string diagnostic;
};

// ─── GltfMeshImporter ──────────────────────────────────────────────────────

/// glTF 2.0 static mesh importer.  Stateless — every call is
/// independent, so the same instance can be used from several
/// streaming workers without a mutex.
class GltfMeshImporter
{
public:
    GltfMeshImporter() noexcept  = default;
    ~GltfMeshImporter() noexcept = default;

    // ── Import entry points ───────────────────────────────────────────────

    /// Import geometry from bytes. The source path labels the output mesh.
    /// External buffer references are not resolved.
    ///
    /// Threading: reentrant — no instance state is mutated during
    /// the parse, so several threads can call `Import` on the same
    /// importer concurrently.
    [[nodiscard]] static GltfImportResult ImportFromBytes(
        const std::vector<std::uint8_t>& bytes,
        const std::string&               sourcePath,
        std::uint64_t                    meshId);

    /// Import from a file path.  Convenience wrapper that reads the
    /// file and forwards to `ImportFromBytes`.  Used by the editor
    /// and by the cook pipeline; the streaming manager prefers the
    /// bytes variant because the bytes already came from the
    /// `IAssetSource`.
    [[nodiscard]] static GltfImportResult ImportFromFile(
        const std::string& filePath,
        std::uint64_t      meshId);

private:
    friend std::optional<StaticModel> ImportStaticModel(const std::vector<std::uint8_t>&, std::string&);

    // ─── GLB parsing ──────────────────────────────────────────────────────

    /// GLB header: 12 bytes (magic, version, length).
    [[nodiscard]] static bool ParseGlbHeader(const std::vector<std::uint8_t>& bytes,
                                             std::uint32_t& outVersion,
                                             std::uint32_t& outTotalLength);

    /// Extract the JSON chunk and the BIN chunk from a GLB payload.
    /// Returns false if the GLB structure is invalid.
    [[nodiscard]] static bool ExtractGlbChunks(const std::vector<std::uint8_t>& bytes,
                                               std::vector<std::uint8_t>& outJson,
                                               std::vector<std::uint8_t>& outBin);

    // ─── glTF JSON parsing ────────────────────────────────────────────────

    /// Minimal JSON-to-mesh pipeline.  Parses the glTF JSON structure,
    /// validates accessor counts, extracts vertices and indices from
    /// the binary buffer, and populates the `MeshAsset`.
    [[nodiscard]] static GltfImportResult ParseGltfJson(
        const std::string&               jsonText,
        const std::vector<std::uint8_t>& binData,
        const std::string&               sourcePath,
        std::uint64_t                    meshId,
        StaticModel*                     model = nullptr);
};

} // namespace SagaEngine::Resources
