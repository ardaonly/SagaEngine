// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Input/Types/InputTypes.h"
#include <array>
#include <cstddef>

namespace SagaEngine::Input
{
struct HapticLevels
{
    float low = 0, high = 0, leftTrigger = 0, rightTrigger = 0;
};

struct HapticEffect
{
    HapticLevels levels;                // Normalized [0, 1] per motor.
    uint32_t durationMs = 100;          // One pulse, including its attack and release.
    uint32_t attackMs = 0, releaseMs = 0;
    uint32_t gapMs = 0;                // Silence between pulses.
    uint8_t pulses = 1;
    uint8_t priority = 0;               // Highest audible tier wins, peers add.
};

using HapticHandle = uint64_t;           // Zero means no effect was scheduled.

struct HapticDevice
{
    DeviceId id = kInvalidDeviceId;
    bool rumble = false, triggers = false;
    float gain = 1;
    uint32_t active = 0, writeFailures = 0;
};

enum class HapticMotors : uint8_t { Body, Triggers };

class IHapticOutput
{
public:
    virtual ~IHapticOutput() = default;
    // A zero pair stops this bank. The driver must expire nonzero writes on its own.
    virtual bool WriteMotors(DeviceId id, HapticMotors bank, uint16_t a, uint16_t b,
                             uint32_t durationMs) noexcept = 0;
};

/// Local input-thread output. Times use the backend's frame clock, never simulation ticks.
/// The output must outlive the mixer. Disconnect before releasing the native handle.
class HapticMixer final
{
public:
    static constexpr std::size_t kMaxDevices = 8;
    static constexpr std::size_t kMaxEffectsPerDevice = 16;
    static constexpr uint32_t kMaxPatternMs = 60000;
    static constexpr uint32_t kWatchdogMs = 120;

    explicit HapticMixer(IHapticOutput& output) noexcept : m_output(output) {}
    HapticMixer(const HapticMixer&) = delete;
    HapticMixer& operator=(const HapticMixer&) = delete;

    // Platform lifecycle. A backwards sample never rewinds an effect.
    bool Connect(DeviceId id, bool rumble, bool triggers) noexcept;
    void Disconnect(DeviceId id) noexcept;
    void Reset() noexcept;
    void Advance(uint64_t nowUs) noexcept;
    void SetFocused(bool focused) noexcept;

    // Slots can be empty. Copy device IDs, not pointers, across polls.
    [[nodiscard]] const HapticDevice* DeviceAt(std::size_t index) const noexcept;
    [[nodiscard]] const HapticDevice* Device(DeviceId id) const noexcept;
    [[nodiscard]] HapticHandle Play(DeviceId id, const HapticEffect& effect) noexcept;
    bool Stop(HapticHandle handle) noexcept;
    void StopDevice(DeviceId id) noexcept;
    void StopAll() noexcept;
    bool SetGain(DeviceId id, float gain) noexcept;
    [[nodiscard]] bool Focused() const noexcept { return m_focused; }

private:
    struct Voice
    {
        HapticHandle handle = 0;
        uint64_t startUs = 0;
        HapticEffect effect;
    };
    struct Bank
    {
        uint16_t a = 0, b = 0;
        uint64_t sentUs = 0;
        uint32_t durationMs = 0;
        bool retry = false;
    };
    struct Pad
    {
        HapticDevice info;
        std::array<Voice, kMaxEffectsPerDevice> voices{};
        Bank body, triggers;
    };

    Pad* Find(DeviceId id) noexcept;
    void Mix(Pad& pad) noexcept;
    void Send(Pad& pad, Bank& bank, HapticMotors motors, float a, float b, uint32_t ms) noexcept;
    IHapticOutput& m_output;
    std::array<Pad, kMaxDevices> m_pads{};
    uint64_t m_nowUs = 0;
    HapticHandle m_next = 1;
    bool m_focused = true;
};
} // namespace SagaEngine::Input
