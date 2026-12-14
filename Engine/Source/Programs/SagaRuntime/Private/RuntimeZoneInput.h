// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "RuntimeHost.h"

#include <cstdint>
#include <optional>
#include <filesystem>
#include <memory>
#include <string>

namespace SagaRuntimeApp
{
class RuntimeScriptInputPort;

struct ZoneInputDifference
{
    std::uint32_t command = 0;    // One-based ordinal, independent of network sequence.
    std::uint32_t tickOffset = 0; // Zero-based relative to the first recorded tick.
    const char* field = "";
    double expected = 0;
    double actual = 0;
};

struct ZonePredictionReport
{
    std::uint32_t sequence = 0;
    std::uint32_t confirmed = 0;
    std::uint32_t corrections = 0;
    std::uint64_t replayed = 0;
    float x = 0, y = 0, z = 0;
};

struct ZoneInputReport
{
    std::uint32_t commands = 0;
    std::uint32_t ticks = 0;
    std::uint32_t clamped = 0;
    float x = 0, y = 0, z = 0;
    std::string hash;
    std::optional<ZoneInputDifference> difference;
};

// Optional local Play transport. The input port must outlive the session.
class RuntimeZoneInput final
{
public:
    explicit RuntimeZoneInput(RuntimeScriptInputPort& input);
    ~RuntimeZoneInput();
    [[nodiscard]] bool Start(const std::filesystem::path& recording = {});
    // Blocking headless verification. Only the private zone receives commands.
    [[nodiscard]] bool Replay(const std::filesystem::path& file, std::string expected = {},
                              const InputBaselineOptions& baseline = {});
    [[nodiscard]] const ZoneInputReport& Report() const noexcept { return report_; }
    [[nodiscard]] const ZonePredictionReport& Prediction() const noexcept { return prediction_; }
    [[nodiscard]] bool Step(std::uint32_t localHz);
    [[nodiscard]] bool Finish();
    [[nodiscard]] const std::string& Error() const noexcept { return error_; }
    [[nodiscard]] std::uint32_t Acknowledged() const noexcept { return acknowledged_; }

private:
    struct Session;
    bool Fail(const char* message);
    bool Prepare();
    bool Open();
    bool Drain();
    bool Pump();
    void Predict();
    ZonePredictionReport prediction_;
    ZoneInputReport report_;
    RuntimeScriptInputPort& input_;
    std::unique_ptr<Session> session_;
    std::string error_;
    std::uint32_t acknowledged_ = 0;
};
} // namespace SagaRuntimeApp
