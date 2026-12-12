// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/ECS/ComponentSerializerRegistry.h"
#include <cstring>
#include <mutex>

namespace SagaEngine::ECS {

ComponentSerializerRegistry& ComponentSerializerRegistry::Instance() {
    static ComponentSerializerRegistry instance;
    return instance;
}

ComponentTypeId ComponentSerializerRegistry::GetComponentTypeId(const char* name) const {
    if (!name) return INVALID_COMPONENT_TYPE;
    std::lock_guard lock(_mutex);
    const auto it = _nameToId.find(name);
    return it == _nameToId.end() ? INVALID_COMPONENT_TYPE : it->second;
}

const char* ComponentSerializerRegistry::GetComponentName(ComponentTypeId id) const {
    std::lock_guard lock(_mutex);
    if (!_serializers.contains(id)) return nullptr;
    const auto* metadata = ComponentRegistry::Instance().Find(id);
    return metadata ? metadata->name.c_str() : nullptr;
}

const Serializer* ComponentSerializerRegistry::GetSerializer(ComponentTypeId id) const {
    std::lock_guard lock(_mutex);
    const auto it = _serializers.find(id);
    return it == _serializers.end() ? nullptr : it->second.get();
}

void ComponentSerializerRegistry::Reset() {
    std::lock_guard lock(_mutex);
    _serializers.clear();
    _nameToId.clear();
}

} // namespace SagaEngine::ECS
