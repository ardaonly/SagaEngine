// SPDX-License-Identifier: MPL-2.0

#include "RuntimeHost.h"

#include "RuntimeFrameLoop.h"

namespace SagaRuntimeApp
{

std::string RuntimeInputOptions::Validate(bool smokeInteractions) const
{
    if (!baseline.write.empty() && !baseline.check.empty())
        return "Choose --write-input-baseline or --check-input-baseline.";
    if ((!baseline.write.empty() || !baseline.check.empty()) && replay.empty())
        return "An input baseline requires --replay-input.";
    if (!replayMap.empty() && replay.empty()) return "--replay-map requires --replay-input.";
    if (!replay.empty() && (!recording.empty() || smokeInteractions))
        return "--replay-input cannot be combined with --record-input or --smoke-interactions.";
    if (!expectedHash.empty() && (replay.empty() || expectedHash.size() != 16 ||
        expectedHash.find_first_not_of("0123456789abcdef") != std::string::npos))
        return "--expect-input-hash requires --replay-input and 16 lowercase hexadecimal digits.";
    return {};
}

RuntimeHost::RuntimeHost(std::filesystem::path playEnvelope, bool headless,
                         bool smokeInteractions, RuntimeInputOptions input,
                         RuntimeNetOptions net, RuntimeGraphicsOptions graphics,
                         std::string exportRunId)
    : playEnvelope_(std::move(playEnvelope))
    , headless_(headless)
    , smokeInteractions_(smokeInteractions)
    , legacyGenericMode_(false)
    , input_(std::move(input))
    , net_(std::move(net))
    , graphics_(graphics)
    , exportRunId_(std::move(exportRunId))
{
}

RuntimeHostResult RuntimeHost::Run() const
{
    return RunRuntimeFrameLoop(
        playEnvelope_, headless_, smokeInteractions_, legacyGenericMode_, input_, net_, graphics_, exportRunId_);
}

} // namespace SagaRuntimeApp
