// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Audio/Microphone.h"

#include <miniaudio.h>

#include <algorithm>
#include <cstring>

namespace SagaEngine::Audio
{
namespace
{
class DeviceInput final : public Microphone
{
    ma_pcm_rb queue_{};
    ma_device device_{};
    bool queued_ = false;
    bool opened_ = false;

    // Single producer. The device callback never allocates or takes a game
    // lock. If a stalled game fills the queue, drop the excess input.
    static void Receive(ma_device* device, void*, const void* input, ma_uint32 frames)
    {
        auto& queue = *static_cast<ma_pcm_rb*>(device->pUserData);
        const auto* data = static_cast<const float*>(input);
        while (data && frames)
        {
            void* dest = nullptr;
            auto count = frames;
            if (ma_pcm_rb_acquire_write(&queue, &count, &dest) != MA_SUCCESS || !count) break;
            std::memcpy(dest, data, count * sizeof(float));
            if (ma_pcm_rb_commit_write(&queue, count) != MA_SUCCESS) break;
            frames -= count;
            data += count;
        }
    }

public:
    bool Start()
    {
        if (ma_pcm_rb_init(ma_format_f32, 1, QueueFrames, nullptr, nullptr, &queue_) != MA_SUCCESS)
            return false;
        queued_ = true;
        auto config = ma_device_config_init(ma_device_type_capture);
        config.capture.channels = 1;
        config.capture.format = ma_format_f32;
        config.sampleRate = SampleRate;
        config.pUserData = &queue_;
        config.dataCallback = Receive;
        if (ma_device_init(nullptr, &config, &device_) != MA_SUCCESS) return false;
        opened_ = true;
        return device_.pContext->backend != ma_backend_null && ma_device_start(&device_) == MA_SUCCESS;
    }

    ~DeviceInput() override
    {
        if (opened_) ma_device_uninit(&device_);
        if (queued_) ma_pcm_rb_uninit(&queue_);
    }

    bool Running() const override { return ma_device_is_started(&device_) != 0; }

    std::size_t Read(std::span<float> samples) override
    {
        void* data = nullptr;
        auto count = static_cast<ma_uint32>(std::min<std::size_t>(samples.size(), QueueFrames));
        if (ma_pcm_rb_acquire_read(&queue_, &count, &data) != MA_SUCCESS || !count) return 0;
        std::memcpy(samples.data(), data, count * sizeof(float));
        ma_pcm_rb_commit_read(&queue_, count);
        return count;
    }
};
} // namespace

std::unique_ptr<Microphone> Microphone::Open()
{
    auto input = std::make_unique<DeviceInput>();
    if (!input->Start()) return {};
    return input;
}
} // namespace SagaEngine::Audio
