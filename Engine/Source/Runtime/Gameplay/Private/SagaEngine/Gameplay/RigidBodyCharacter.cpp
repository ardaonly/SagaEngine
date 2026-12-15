// SPDX-License-Identifier: MPL-2.0
#include "CharacterMotorImpl.h"
#include "SagaEngine/Physics/RigidBodyWorld.h"

namespace SagaEngine::Gameplay
{
CharacterMoveResult MoveCharacter(const Physics::RigidBodyWorld& world,
                                  const Physics::CollisionShape& shape,
                                  const Math::Vec3& position,
                                  const Math::Vec3& displacement,
                                  const CharacterMoveSettings& settings)
{
    return Detail::MoveCharacterImpl(world, shape, position, displacement, settings);
}
} // namespace SagaEngine::Gameplay
