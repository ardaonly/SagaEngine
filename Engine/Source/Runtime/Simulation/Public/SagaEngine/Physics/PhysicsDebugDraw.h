// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <SagaEngine/DebugDraw/DebugDraw.h>
#include <SagaEngine/Physics/CollisionEvent.h>

namespace SagaEngine::Math { class HeightField; }

namespace SagaEngine::Physics
{
// Append to an open frame on the caller's thread. No world access or solver callbacks.
// Use the body origin, not its centre of mass. Terrain requires the source mesh.
bool DrawCollider(DebugDraw::Recorder& draw, const CollisionShape& shape,
                  Math::Vec3 origin, Math::Quat rotation, DebugDraw::Style style = {});

// Use the terrain body's local-world transform, including any origin rebase.
// Stops at the first rejected triangle, leaving the accepted prefix in the frame.
bool DrawTerrain(DebugDraw::Recorder& draw, const Math::HeightField& field,
                 Math::Vec3 origin, Math::Quat rotation, DebugDraw::Style style = {});

// Normals are in world space. Pass zero length for just the point.
void DrawContactPoint(DebugDraw::Recorder& draw, Math::Vec3 point, Math::Vec3 normal,
                      float normalLength, DebugDraw::Style style = {});

// Exit events retain the pair's last known points. The caller controls their lifetime.
void DrawContacts(DebugDraw::Recorder& draw, const CollisionEvent& event,
                  float normalLength, DebugDraw::Style style = {});
} // namespace SagaEngine::Physics
