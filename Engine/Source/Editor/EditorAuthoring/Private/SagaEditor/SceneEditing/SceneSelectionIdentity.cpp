// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/SceneEditing/SceneSelectionIdentity.h"
#include "SagaEngine/Core/Encoding/Hash.h"

namespace SagaEditor
{
SelectableId SceneSelectionId(std::string_view sceneId,
                              std::string_view entityId) noexcept
{
    namespace Hash = SagaEngine::Core::Hash;
    std::uint64_t hash = Hash::Fnv1a64(sceneId);
    hash = Hash::Fnv1a64Byte(hash, 0xffU);
    hash = Hash::Fnv1a64(entityId, hash);
    return hash == kInvalidSelectableId ? 1 : hash;
}
}
