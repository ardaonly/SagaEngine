// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Input/Haptics/HapticMixer.h"
#include <algorithm>
#include <cmath>

namespace SagaEngine::Input
{
namespace
{
bool Unit(float x) noexcept { return x >= 0 && x <= 1; }

bool Valid(const HapticEffect& e) noexcept
{
    const auto& v = e.levels;
    if (!Unit(v.low) || !Unit(v.high) || !Unit(v.leftTrigger) || !Unit(v.rightTrigger) ||
        !e.pulses || !e.durationMs || uint64_t(e.attackMs) + e.releaseMs > e.durationMs)
        return false;
    return uint64_t(e.durationMs) * e.pulses + uint64_t(e.gapMs) * (e.pulses - 1)
        <= HapticMixer::kMaxPatternMs;
}

uint16_t Motor(float value) noexcept
{
    return static_cast<uint16_t>(std::lround(value * 65535.f));
}
} // namespace

HapticMixer::Pad* HapticMixer::Find(DeviceId id) noexcept
{
    if (id)
        for (auto& pad : m_pads)
            if (pad.info.id == id) return &pad;
    return nullptr;
}

const HapticDevice* HapticMixer::DeviceAt(std::size_t index) const noexcept
{
    if (index >= m_pads.size() || !m_pads[index].info.id) return nullptr;
    return &m_pads[index].info;
}

const HapticDevice* HapticMixer::Device(DeviceId id) const noexcept
{
    for (const auto& pad : m_pads)
        if (id && pad.info.id == id) return &pad.info;
    return nullptr;
}

bool HapticMixer::Connect(DeviceId id, bool rumble, bool triggers) noexcept
{
    if (!id || Find(id)) return false;
    for (auto& pad : m_pads)
    {
        if (pad.info.id) continue;
        pad.info = {id, rumble, triggers};
        return true;
    }
    return false;
}

void HapticMixer::Disconnect(DeviceId id) noexcept
{
    if (auto* pad = Find(id))
    {
        StopDevice(id);
        *pad = {};
    }
}

void HapticMixer::Reset() noexcept
{
    for (auto& pad : m_pads)
        if (pad.info.id) Disconnect(pad.info.id);
    // SDL may restart its clock after shutdown. Never recycle old effect handles.
    m_nowUs = 0;
    m_focused = true;
}

void HapticMixer::SetFocused(bool focused) noexcept
{
    if (m_focused && !focused) StopAll();
    m_focused = focused;
}

bool HapticMixer::SetGain(DeviceId id, float gain) noexcept
{
    auto* pad = Find(id);
    if (!pad || !Unit(gain)) return false;
    pad->info.gain = gain;
    if (gain == 0) StopDevice(id);
    else Mix(*pad);
    return true;
}

HapticHandle HapticMixer::Play(DeviceId id, const HapticEffect& effect) noexcept
{
    auto* pad = Find(id);
    if (!pad || !m_focused || !pad->info.gain || !Valid(effect)) return 0;
    const auto& v = effect.levels;
    if (!(pad->info.rumble && (v.low || v.high)) &&
        !(pad->info.triggers && (v.leftTrigger || v.rightTrigger))) return 0;

    // At capacity only a strictly higher priority can displace the weakest voice.
    auto* target = &pad->voices.front();
    for (auto& voice : pad->voices)
    {
        if (!voice.handle) { target = &voice; break; }
        if (voice.effect.priority < target->effect.priority) target = &voice;
    }
    if (target->handle && target->effect.priority >= effect.priority) return 0;
    if (!m_next) ++m_next;
    *target = {m_next++, m_nowUs, effect};
    Mix(*pad);
    return target->handle;
}

bool HapticMixer::Stop(HapticHandle handle) noexcept
{
    if (!handle) return false;
    for (auto& pad : m_pads)
        for (auto& voice : pad.voices)
            if (voice.handle == handle)
            {
                voice.handle = 0;
                Mix(pad);
                return true;
            }
    return false;
}

void HapticMixer::StopDevice(DeviceId id) noexcept
{
    if (auto* pad = Find(id))
    {
        for (auto& voice : pad->voices) voice.handle = 0;
        Mix(*pad);
    }
}

void HapticMixer::StopAll() noexcept
{
    for (auto& pad : m_pads)
        if (pad.info.id) StopDevice(pad.info.id);
}

void HapticMixer::Advance(uint64_t nowUs) noexcept
{
    m_nowUs = std::max(m_nowUs, nowUs);
    for (auto& pad : m_pads)
        if (pad.info.active || pad.body.retry || pad.triggers.retry) Mix(pad);
}

void HapticMixer::Mix(Pad& pad) noexcept
{
    HapticLevels mix{};
    uint8_t priority = 0;
    uint32_t lease = kWatchdogMs;
    pad.info.active = 0;
    for (auto& voice : pad.voices)
    {
        if (!voice.handle) continue;
        const auto& e = voice.effect;
        const uint64_t elapsed = m_nowUs - voice.startUs;
        const uint64_t period = (uint64_t(e.durationMs) + e.gapMs) * 1000;
        const uint64_t length = uint64_t(e.durationMs) * 1000;
        if (elapsed >= period * (e.pulses - 1) + length)
        {
            voice.handle = 0;
            continue;
        }
        ++pad.info.active;
        const auto offset = elapsed % period;
        if (offset >= length || e.priority < priority) continue;
        const auto left = length - offset;
        float scale = 1.f;
        if (offset < e.attackMs * 1000u) scale = float(offset) / (e.attackMs * 1000.f);
        if (left < e.releaseMs * 1000u) scale = float(left) / (e.releaseMs * 1000.f);
        if (scale == 0) continue;
        if (e.priority > priority)
        {
            priority = e.priority;
            mix = {};
            lease = kWatchdogMs;
        }
        lease = std::min(lease, static_cast<uint32_t>((left + 999) / 1000));
        mix.low += e.levels.low * scale;
        mix.high += e.levels.high * scale;
        mix.leftTrigger += e.levels.leftTrigger * scale;
        mix.rightTrigger += e.levels.rightTrigger * scale;
    }
    if (pad.info.rumble) Send(pad, pad.body, HapticMotors::Body, mix.low, mix.high, lease);
    if (pad.info.triggers)
        Send(pad, pad.triggers, HapticMotors::Triggers, mix.leftTrigger, mix.rightTrigger, lease);
}

void HapticMixer::Send(Pad& pad, Bank& bank, HapticMotors motors,
                       float a, float b, uint32_t ms) noexcept
{
    const auto first = Motor(std::min(a, 1.f) * pad.info.gain);
    const auto second = Motor(std::min(b, 1.f) * pad.info.gain);
    if (!first && !second) ms = 0;
    if (!bank.retry && bank.a == first && bank.b == second)
    {
        if (!ms) return;
        // Refresh long pulses halfway through a lease. Never let an old lease
        // outlive a shorter replacement at the same amplitude.
        const auto age = (m_nowUs - bank.sentUs) / 1000;
        if (age < bank.durationMs && bank.durationMs - age <= ms &&
            (bank.durationMs - age == ms || age < bank.durationMs / 2)) return;
    }
    if (m_output.WriteMotors(pad.info.id, motors, first, second, ms))
        bank = {first, second, m_nowUs, ms, false};
    else
    {
        ++pad.info.writeFailures;
        // A failed stop needs retries only while a previous write can still run.
        bank.retry = ms != 0 || (m_nowUs - bank.sentUs) / 1000 < bank.durationMs;
        if (!bank.retry) bank = {};
    }
}
} // namespace SagaEngine::Input
