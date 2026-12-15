// SPDX-License-Identifier: MPL-2.0
#include "CharacterCrushCases.h"
#include "SagaEngine/Physics/RigidBodyWorld.h"

namespace
{
using SagaEngine::Physics::RigidBodyWorld;

TEST(RigidBodyCharacterTests, PinnedRiderStaysBelowRoofAndRecoversOnDescent)
{
    using SagaEngine::Gameplay::Tests::LiftCrush;
    LiftCrush<RigidBodyWorld>(0.50F,0.01F,200);
    LiftCrush<RigidBodyWorld>(0.10F,0.01F,200);
    LiftCrush<RigidBodyWorld>(0.10F,0.00F,200);
    LiftCrush<RigidBodyWorld>(0.10F,0.01F,1);
}

TEST(RigidBodyCharacterTests, RecoverySweepsAgainstOtherSolids)
{
    SagaEngine::Gameplay::Tests::BlockedCorrection<RigidBodyWorld>();
}
} // namespace
