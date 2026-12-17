// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Replay/ReplayPreview.h"

namespace SagaSandbox
{
class ReplayLabSession final : public SagaEngine::Replay::ReplayPreview
{
public:
    [[nodiscard]] SagaEngine::Replay::WorldRecordResult OpenDemo();
};
} // namespace SagaSandbox
