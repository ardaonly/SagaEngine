// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Math/Transform.h"
#include "SagaEngine/Render/Materials/MeshAsset.h"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace SagaEngine::Resources::Gltf
{
using Json = nlohmann::json;
using Bytes = std::vector<std::uint8_t>;

std::uint32_t Unsigned(const Json& value);
const Json& ArrayField(const Json& parent, const char* key);
std::string Label(const Json& entry, const std::string& fallback);
bool HasGlbHeader(const Bytes& bytes);
Json ReadGlb(const Bytes& bytes, Bytes& bin);
bool CheckExtensions(const Json& root, std::vector<std::string>* omissions);
Math::Transform LocalTransform(const Json& node);
Math::Quat UnitRotation(Math::Quat rotation, float tolerance = 0.002f);

// Visit the active scene in parent-first order. Parent indexes refer to
// previous visits, even when the glTF node array is in a different order.
using NodeVisitor = std::function<void(std::uint32_t, std::optional<std::size_t>)>;
void VisitNodes(const Json& root, unsigned maxDepth, const NodeVisitor& visitNode);

struct Accessor
{
    const std::uint8_t* data;
    std::uint32_t count;
    std::size_t stride;
    std::size_t width;
    bool signedInteger;
    bool normalized;

    float Value(std::uint32_t element, unsigned axis) const;
};

enum class Encoding { Float, Index, PositionOrUv, Direction, Joints, Weights, Rotation };

Accessor ResolveAccessor(const Json& root, const Bytes& bytes, const Json& id,
                         const char* type, std::size_t components, std::size_t limit,
                         Encoding encoding = Encoding::Float);

Render::MeshAsset ReadGeometry(const Json& root, const Json& primitive, const Bytes& bin,
                               bool quantized);
} // namespace SagaEngine::Resources::Gltf
