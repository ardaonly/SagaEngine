// SPDX-License-Identifier: MPL-2.0
#pragma once

namespace Saga { struct WindowMetrics; }

namespace SagaSandbox
{
class DebugHud;
struct SandboxInput;

/// Begin before scenario update. The host ends the frame after the scene and game UI.
void BeginDebugFrame(SandboxInput& input, DebugHud& hud, const Saga::WindowMetrics& metrics,
                     float dt, bool focused);
} // namespace SagaSandbox
