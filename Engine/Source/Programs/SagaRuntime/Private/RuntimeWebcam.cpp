// SPDX-License-Identifier: MPL-2.0
#include "RuntimeWebcam.h"

#include "RuntimePlayWarnings.h"

#include <algorithm>
#include <cmath>

namespace SagaRuntimeApp
{
void RuntimeWebcam::SetInteractive(bool interactive)
{
    interactive_ = interactive;
    if (!interactive) Reset();
}

void RuntimeWebcam::Suspend()
{
    device_.reset();
    frame_ = {};
    std::fill(previous_.begin(), previous_.end(), 0);
    previous_.clear();
    ready_ = false;
    brightness_ = left_ = right_ = 0;
}

void RuntimeWebcam::Reset()
{
    Suspend();
    requested_ = visible_ = false;
    mirrored_ = true;
}

void RuntimeWebcam::Fail()
{
    Reset();
    access_ = Access::Unavailable;
    WarnPlay("webcam", "Runtime.Webcam.Unavailable",
             "The webcam could not start or stopped responding. Check the device and camera permissions.",
             "Webcam");
}

void RuntimeWebcam::Poll(bool focused, bool revoke, const std::function<bool()>& confirm,
    const std::function<std::unique_ptr<WebcamDevice>()>& open, Clock::time_point now)
{
    if (!interactive_) return;
    if (revoke && (requested_ || access_ == Access::Allowed))
    {
        Reset();
        access_ = Access::Unavailable;
    }
    if (!requested_) return;
    if (!focused)
    {
        if (device_) Suspend();
        return;
    }
    if (access_ == Access::Ask)
    {
        if (confirm && confirm()) access_ = Access::Allowed;
        else
        {
            Reset();
            access_ = Access::Unavailable;
        }
        // Recheck focus after the modal dialog, before touching any device.
        return;
    }
    if (!device_)
    {
        device_ = open();
        if (!device_) return Fail();
        lastFrame_ = now;
    }
    switch (device_->Read(frame_))
    {
    case WebcamDevice::Status::Lost: return Fail();
    case WebcamDevice::Status::Waiting:
        if (now - lastFrame_ > std::chrono::seconds(5)) return Fail();
        if (now - lastFrame_ > std::chrono::milliseconds(200)) left_ = right_ = 0;
        return;
    case WebcamDevice::Status::Frame:
        if (!frame_.width || frame_.width > 320 || !frame_.height || frame_.height > 240 || frame_.width % 2 ||
            frame_.rgba.size() != std::size_t(frame_.width) * frame_.height * 4) return Fail();
        lastFrame_ = now;
        Measure();
        ready_ = true;
        ++serial_;
    }
}

void RuntimeWebcam::Measure()
{
    const std::size_t pixels = frame_.rgba.size() / 4;
    const bool compare = ready_ && previous_.size() == pixels;
    previous_.resize(pixels);
    unsigned sum = 0, left = 0, right = 0;
    for (std::size_t i = 0; i < pixels; ++i)
    {
        const auto* rgb = &frame_.rgba[4 * i];
        const int light = (77 * rgb[0] + 150 * rgb[1] + 29 * rgb[2]) >> 8;
        // Ignore small fluctuations in exposure and sensor noise.
        if (compare && std::abs(light - previous_[i]) >= 24)
            ++(i % frame_.width < frame_.width / 2 ? left : right);
        sum += light;
        previous_[i] = static_cast<std::uint8_t>(light);
    }
    brightness_ = 100.f * sum / (255.f * pixels);
    left_ = 200.f * left / pixels;
    right_ = 200.f * right / pixels;
}

bool RuntimeWebcam::Command(Operation operation, const std::array<float, 4>& numbers, float& result)
{
    result = 0;
    const bool available = interactive_ && access_ != Access::Unavailable;
    switch (operation)
    {
    case Operation::WebcamEnable: requested_ = available; break;
    case Operation::WebcamDisable: Reset(); break;
    case Operation::WebcamReady: result = ready_; break;
    case Operation::WebcamUnavailable: result = !available; break;
    case Operation::WebcamBrightness: result = brightness_; break;
    case Operation::WebcamMotion: result = (left_ + right_) * .5f; break;
    case Operation::WebcamLeft: result = mirrored_ ? right_ : left_; break;
    case Operation::WebcamRight: result = mirrored_ ? left_ : right_; break;
    case Operation::WebcamShow:
        if (!(numbers[2] > 0)) return false;
        x_ = std::clamp(numbers[0], 0.f, 100.f);
        y_ = std::clamp(numbers[1], 0.f, 100.f);
        width_ = std::clamp(numbers[2], 1.f, 100.f);
        visible_ = true;
        break;
    case Operation::WebcamHide: visible_ = false; break;
    case Operation::WebcamMirror: mirrored_ = numbers[0] != 0; break;
    default: return false;
    }
    return true;
}
} // namespace SagaRuntimeApp
