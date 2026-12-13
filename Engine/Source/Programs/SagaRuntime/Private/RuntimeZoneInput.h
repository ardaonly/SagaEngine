// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

namespace SagaRuntimeApp
{
class RuntimeScriptInputPort;

// Optional local Play transport. The input port must outlive the session.
class RuntimeZoneInput final
{
public:
    explicit RuntimeZoneInput(RuntimeScriptInputPort& input);
    ~RuntimeZoneInput();
    [[nodiscard]] bool Start(const std::filesystem::path& recording = {});
    [[nodiscard]] bool Step(std::uint32_t localHz);
    [[nodiscard]] bool Finish();
    [[nodiscard]] const std::string& Error() const noexcept { return error_; }
    [[nodiscard]] std::uint32_t Acknowledged() const noexcept { return acknowledged_; }

private:
    struct Session;
    bool Fail(const char* message);
    bool Pump();
    RuntimeScriptInputPort& input_;
    std::unique_ptr<Session> session_;
    std::string error_;
    std::uint32_t acknowledged_ = 0;
};
} // namespace SagaRuntimeApp
