// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "RuntimeZoneInput.h"

#include <array>
#include <string>
#include <string_view>

namespace SagaEngine::Input { class InputReplay; }
namespace SagaEngine::ServerAuthority::Simulation { struct AuthoritativeMovementResult; }

namespace SagaRuntimeApp
{
// One replay session. Prepare and Finish run on the caller, Observe runs
// only on the zone thread between startup and join.
class RuntimeInputBaseline final
{
public:
    [[nodiscard]] std::string Prepare(const InputBaselineOptions&, const SagaEngine::Input::InputReplay&);
    void Observe(const SagaEngine::ServerAuthority::Simulation::AuthoritativeMovementResult&) noexcept;
    [[nodiscard]] std::string Finish(ZoneInputReport&, bool canPublish) const;

private:
    void Field(std::uint32_t index, std::uint32_t column, std::uint32_t value) noexcept;
    std::string bytes_;
    std::filesystem::path output_;
    std::uint32_t count_ = 0;
    std::optional<ZoneInputDifference> difference_;
};
} // namespace SagaRuntimeApp
