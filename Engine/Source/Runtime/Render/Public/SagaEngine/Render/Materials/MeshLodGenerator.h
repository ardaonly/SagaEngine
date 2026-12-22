// SPDX-License-Identifier: MPL-2.0
/// @file MeshLodGenerator.h
/// @brief Makes a mesh's coarser levels of detail from its first one.
///
/// Layer  : SagaEngine / Render / Materials
/// Purpose: A mesh that arrives with one level gets up to three more, each
///          with about half the triangles of the one before, simplified by
///          meshoptimizer. Each level starts at the distance where the error
///          it adds covers about one pixel, so it is drawn only once the
///          change can no longer be seen.

#pragma once

#include "SagaEngine/Render/Materials/MeshAsset.h"

#include <cstdint>

namespace SagaEngine::Render
{

/// How GenerateMeshLods makes the levels.
struct MeshLodGeneration
{
    /// Meshes with fewer triangles keep the one level they have.
    std::uint32_t minimumTriangles = 256;
    /// How large the error a level adds may look where it starts, in pixels
    /// of a 1080 pixel tall, 60 degree view.
    float pixelError = 1.0f;
    /// A level is kept only if it has at most this share of the triangles
    /// of the level before it.
    float minimumReduction = 0.75f;
};

/// Fills `asset.lods[1]` onwards from `asset.lods[0]` and sets `lodCount`.
/// A mesh that already has more than one level, has fewer triangles than
/// `settings.minimumTriangles`, is not a triangle list or has more than one
/// submesh is left as it is. Each level keeps the first level's vertex
/// layout, its borders and the vertices it still uses, and its
/// `screenDistanceThreshold` is set in the mesh's own units, past the one
/// before it. Returns the number of levels the asset has afterwards.
std::uint8_t GenerateMeshLods(MeshAsset& asset, const MeshLodGeneration& settings = {});

} // namespace SagaEngine::Render
