// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Animation/AnimationClip.h"
#include "SagaEngine/Animation/Skeleton.h"
#include "SagaEngine/Render/Materials/MeshAsset.h"

#include <vector>

namespace SagaEngine::Render
{
/// One skin shared by all its mesh primitives. Vertex influences and clip
/// channels both index skeleton.joints, including any transform-only ancestors.
struct SkinnedModel
{
    Animation::Skeleton skeleton;
    std::vector<MeshAsset> primitives;
    std::vector<Animation::AnimationClip> clips;
};
} // namespace SagaEngine::Render
