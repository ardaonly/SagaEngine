// SPDX-License-Identifier: MPL-2.0
#include "RuntimeAudioSession.h"

#include "RuntimePlayWarnings.h"

#include <algorithm>
#include <cmath>

namespace SagaRuntimeApp
{
namespace
{
using InputDevice = SagaEngine::Audio::Microphone;
constexpr std::size_t Rate = InputDevice::SampleRate;
constexpr std::size_t Capacity = 10 * Rate;
}

void RuntimeAudioSession::StopRecordingPlayback()
{
    if (!recordingPlay_) return;
    Stop(recordingPlay_);
    speech_.erase(recordingPlay_);
    recordingPlay_ = 0;
}

void RuntimeAudioSession::CloseMicrophone()
{
    input_.reset();
    requested_ = false;
    ClearRecording();
}

void RuntimeAudioSession::ClearRecording()
{
    // Sound may have arrived between this frame's poll and a script's Clear.
    // Drain at most one queue so none of it can start the next recording.
    if (input_)
    {
        std::size_t remaining = InputDevice::QueueFrames;
        while (remaining)
        {
            const auto n = input_->Read(std::span(history_).first(remaining));
            if (!n) break;
            remaining -= n;
        }
    }
    level_ = 0;
    head_ = count_ = 0;
    StopRecordingPlayback();
    std::fill(history_.begin(), history_.end(), 0.f);
    std::fill(recording_.begin(), recording_.end(), 0.f);
    recording_.clear();
}

bool RuntimeAudioSession::PollMicrophone(bool focused, bool revoke, const std::function<bool()>& confirm,
    const std::function<std::unique_ptr<InputDevice>()>& open)
{
    if (output_ == Output::Silent) return false;
    if (revoke && (granted_ || requested_))
    {
        CloseMicrophone();
        unavailable_ = true;
        granted_ = false;
    }
    if (!requested_) return false;
    if (!focused)
    {
        // Never collect background audio or join recordings across a focus gap.
        if (!input_) return false;
        input_.reset();
        std::fill(history_.begin(), history_.end(), 0.f);
        head_ = count_ = 0;
        level_ = 0;
        return false;
    }
    if (!granted_)
    {
        if (!confirm())
        {
            unavailable_ = true;
            requested_ = false;
            return false;
        }
        granted_ = true;
    }
    if (!input_) input_ = open();
    if (!input_ || !input_->Running())
    {
        CloseMicrophone();
        unavailable_ = true;
        WarnPlay("sound", "Runtime.Microphone.Unavailable",
                 "The microphone could not start or was disconnected. Check the input device and microphone access.",
                 "Microphone");
        return false;
    }

    // Only the game thread touches history and the saved clip. Bound the work
    // even when the capture thread is filling its queue at the same time.
    history_.resize(Capacity);
    std::size_t read = 0;
    while (read < InputDevice::QueueFrames)
    {
        const auto room = std::min(Capacity - head_, InputDevice::QueueFrames - read);
        const auto n = input_->Read(std::span(history_).subspan(head_, room));
        if (!n) break;
        head_ = (head_ + n) % Capacity;
        count_ = std::min(Capacity, count_ + n);
        read += n;
    }
    if (read)
    {
        // A short peak window catches claps even at a low graphics frame rate.
        const auto window = std::min(count_, std::max(read, Rate / 20));
        float peak = 0;
        for (std::size_t i = 1; i <= window; ++i)
            peak = std::max(peak, std::abs(history_[(head_ + Capacity - i) % Capacity]));
        level_ = peak > 0.001f ? std::clamp(100.f + (100.f / 3.f) * std::log10(peak), 0.f, 100.f) : 0.f;
    }
    return true;
}

bool RuntimeAudioSession::MixMicrophone(SagaEngine::Scripting::ScriptMixOperation op,
    SagaEngine::Scripting::ScriptEntityHandle entity, const std::array<float, 8>& values, double& result)
{
    using Operation = SagaEngine::Scripting::ScriptMixOperation;
    result = 0;
    switch (op)
    {
    case Operation::MicEnable:
        requested_ = output_ != Output::Silent && !unavailable_;
        result = requested_;
        break;
    case Operation::MicDisable:
        CloseMicrophone();
        break;
    case Operation::MicListening: result = input_ != nullptr; break;
    case Operation::MicUnavailable: result = unavailable_ || output_ == Output::Silent; break;
    case Operation::MicLevel: result = level_; break;
    case Operation::MicKeep:
    {
        const float seconds = values[0];
        if (!input_ || !count_ || !(seconds > 0 && seconds <= 10)) break;
        const auto n = std::min(count_, static_cast<std::size_t>(std::ceil(seconds * Rate)));
        const auto start = (head_ + Capacity - n) % Capacity;
        const auto first = std::min(n, Capacity - start);
        recording_.resize(n);
        std::copy_n(history_.begin() + start, first, recording_.begin());
        std::copy_n(history_.begin(), n - first, recording_.begin() + first);
        result = 1;
        break;
    }
    case Operation::MicHasClip: result = !recording_.empty(); break;
    case Operation::MicPlay:
    {
        if (recording_.empty() || !(values[0] >= 0.5f && values[0] <= 2.f) ||
            (entity.IsValid() && !(values[1] > 0 && std::isfinite(values[1])))) break;
        // A game can use the microphone without shipping a sound bank.
        if (!OpenOutput()) break;
        StopRecordingPlayback();
        SagaEngine::Audio::PlaybackOptions options;
        options.pitch = values[0];
        options.range = entity.IsValid() ? values[1] : 0;
        recordingPlay_ = Begin({}, entity, &options, recording_);
        if (recordingPlay_) speech_.insert(recordingPlay_);
        result = recordingPlay_;
        break;
    }
    case Operation::MicStop: StopRecordingPlayback(); break;
    case Operation::MicClear: ClearRecording(); break;
    default: return false;
    }
    return true;
}
} // namespace SagaRuntimeApp
