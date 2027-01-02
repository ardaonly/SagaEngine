// SPDX-License-Identifier: MPL-2.0
#include "RuntimeWebcamDevice.h"

#include <algorithm>

#if defined(__linux__)
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#elif defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#include <atomic>
#include <mutex>
#endif

namespace SagaRuntimeApp
{
bool WebcamFrame::FromYuy2(std::span<const std::uint8_t> bytes, std::uint32_t columns,
    std::uint32_t rows, std::uint32_t stride)
{
    if (!columns || columns % 2 || !rows || columns > 8192 || rows > 8192 ||
        stride < columns * 2 || bytes.size() < std::uint64_t(rows - 1) * stride + columns * 2) return false;
    // Keep only a small preview, with an even width for the two motion zones.
    const auto step = std::max((columns + 319) / 320, (rows + 239) / 240);
    width = std::max(2u, (columns / step) & ~1u);
    height = std::max(1u, rows / step);
    rgba.resize(width * height * 4);
    auto* out = rgba.data();
    const auto channel = [](int value) {
        return static_cast<std::uint8_t>(std::clamp((value + 128) >> 8, 0, 255));
    };
    for (unsigned y = 0; y < height; ++y)
    {
        const auto* row = bytes.data() + std::size_t(y * rows / height) * stride;
        for (unsigned x = 0; x < width; ++x)
        {
            const unsigned source = x * columns / width;
            const auto* pair = row + (source / 2) * 4;
            const int luma = 298 * (pair[(source % 2) * 2] - 16);
            const int u = pair[1] - 128, v = pair[3] - 128;
            *out++ = channel(luma + 409 * v);
            *out++ = channel(luma - 100 * u - 208 * v);
            *out++ = channel(luma + 516 * u);
            *out++ = 255;
        }
    }
    return true;
}

#if defined(__linux__)
namespace
{
class LinuxWebcam final : public WebcamDevice
{
    int fd_ = -1;
    bool streaming_ = false;
    v4l2_pix_format format_{};
    std::vector<std::span<std::uint8_t>> buffers_;
    bool Call(unsigned long code, void* data)
    {
        int result;
        do { result = ioctl(fd_, code, data); } while (result < 0 && errno == EINTR);
        return result == 0;
    }

public:
    ~LinuxWebcam() override
    {
        auto type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        if (streaming_) Call(VIDIOC_STREAMOFF, &type);
        for (auto buffer : buffers_) munmap(buffer.data(), buffer.size());
        if (fd_ >= 0) close(fd_);
    }

    bool Start(const char* path)
    {
        fd_ = open(path, O_RDWR | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
        if (fd_ < 0) return false;
        v4l2_capability info{};
        if (!Call(VIDIOC_QUERYCAP, &info)) return false;
        const auto caps = info.capabilities & V4L2_CAP_DEVICE_CAPS ? info.device_caps : info.capabilities;
        if (!(caps & V4L2_CAP_VIDEO_CAPTURE) || !(caps & V4L2_CAP_STREAMING) ||
            (caps & V4L2_CAP_VIDEO_M2M)) return false;
        v4l2_format fmt{};
        fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        fmt.fmt.pix.width = 640;
        fmt.fmt.pix.height = 480;
        fmt.fmt.pix.field = V4L2_FIELD_ANY;
        fmt.fmt.pix.pixelformat = V4L2_PIX_FMT_YUYV;
        if (!Call(VIDIOC_S_FMT, &fmt) || fmt.fmt.pix.pixelformat != V4L2_PIX_FMT_YUYV) return false;
        format_ = fmt.fmt.pix;
        v4l2_requestbuffers request{};
        request.type = fmt.type;
        request.memory = V4L2_MEMORY_MMAP;
        request.count = 3;
        if (!Call(VIDIOC_REQBUFS, &request) || !request.count || request.count > 8) return false;
        buffers_.reserve(request.count);
        for (unsigned i = 0; i < request.count; ++i)
        {
            v4l2_buffer buffer{};
            buffer.type = request.type;
            buffer.memory = request.memory;
            buffer.index = i;
            if (!Call(VIDIOC_QUERYBUF, &buffer) || buffer.length > 32 * 1024 * 1024) return false;
            auto* ptr = mmap(nullptr, buffer.length, PROT_READ | PROT_WRITE, MAP_SHARED, fd_, buffer.m.offset);
            if (ptr == MAP_FAILED) return false;
            buffers_.emplace_back(static_cast<std::uint8_t*>(ptr), buffer.length);
            if (!Call(VIDIOC_QBUF, &buffer)) return false;
        }
        streaming_ = Call(VIDIOC_STREAMON, &request.type);
        return streaming_;
    }

    Status Read(WebcamFrame& out) override
    {
        v4l2_buffer buffer{};
        buffer.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buffer.memory = V4L2_MEMORY_MMAP;
        if (!Call(VIDIOC_DQBUF, &buffer)) return errno == EAGAIN ? Status::Waiting : Status::Lost;
        if (buffer.index >= buffers_.size() || buffer.bytesused > buffers_[buffer.index].size())
            return Status::Lost;
        const bool skip = (buffer.flags & V4L2_BUF_FLAG_ERROR) != 0;
        const bool valid = skip || out.FromYuy2(buffers_[buffer.index].first(buffer.bytesused),
            format_.width, format_.height, format_.bytesperline);
        if (!Call(VIDIOC_QBUF, &buffer) || !valid) return Status::Lost;
        return skip ? Status::Waiting : Status::Frame;
    }
};
} // namespace

std::unique_ptr<WebcamDevice> WebcamDevice::Open()
{
    // Some devices expose extra nodes for metadata. Only use a video stream.
    for (unsigned index = 0; index < 32; ++index)
    {
        char path[32];
        std::snprintf(path, sizeof(path), "/dev/video%u", index);
        auto camera = std::make_unique<LinuxWebcam>();
        if (camera->Start(path)) return camera;
    }
    return {};
}

#elif defined(_WIN32)
namespace
{
using Microsoft::WRL::ComPtr;

// One outstanding read. The callback owns no reference back to the game
// or the reader, so a late completion cannot touch a closed scene.
class NextFrame final : public IMFSourceReaderCallback
{
    std::atomic<ULONG> references_{1};
    std::mutex mutex_;
    ComPtr<IMFSample> sample_;
    bool complete_ = false, failed_ = false;

public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override
    {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (id != __uuidof(IUnknown) && id != __uuidof(IMFSourceReaderCallback)) return E_NOINTERFACE;
        *out = static_cast<IMFSourceReaderCallback*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }
    ULONG STDMETHODCALLTYPE Release() override
    {
        const ULONG count = --references_;
        if (!count) delete this;
        return count;
    }
    HRESULT STDMETHODCALLTYPE OnEvent(DWORD, IMFMediaEvent*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnFlush(DWORD) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnReadSample(HRESULT status, DWORD, DWORD flags, LONGLONG, IMFSample* sample) override
    {
        std::lock_guard lock(mutex_);
        failed_ = FAILED(status) || (flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_ENDOFSTREAM |
                                             MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED));
        sample_ = sample;
        complete_ = true;
        return S_OK;
    }

    bool Take(ComPtr<IMFSample>& sample, bool& failed)
    {
        std::lock_guard lock(mutex_);
        if (!complete_) return false;
        complete_ = false;
        failed = failed_;
        sample = std::move(sample_);
        return true;
    }
};

class WindowsWebcam final : public WebcamDevice
{
    ComPtr<IMFMediaSource> source_;
    ComPtr<IMFSourceReader> reader_;
    ComPtr<NextFrame> next_;
    bool com_ = false, media_ = false;
    UINT32 width_ = 0, height_ = 0, stride_ = 0;
    static constexpr DWORD Video = MF_SOURCE_READER_FIRST_VIDEO_STREAM;

    bool Request()
    {
        return SUCCEEDED(reader_->ReadSample(Video, 0, nullptr, nullptr, nullptr, nullptr));
    }

public:
    ~WindowsWebcam() override
    {
        if (reader_) reader_->Flush(Video);
        if (source_) source_->Shutdown();
        reader_.Reset();
        source_.Reset();
        next_.Reset();
        if (media_) MFShutdown();
        if (com_) CoUninitialize();
    }

    bool Start()
    {
        const auto apartment = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        com_ = SUCCEEDED(apartment);
        if (!com_ && apartment != RPC_E_CHANGED_MODE) return false;
        media_ = SUCCEEDED(MFStartup(MF_VERSION));
        if (!media_) return false;
        ComPtr<IMFAttributes> options;
        if (FAILED(MFCreateAttributes(&options, 1)) ||
            FAILED(options->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
                                    MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID))) return false;
        IMFActivate** devices = nullptr;
        UINT32 count = 0;
        if (FAILED(MFEnumDeviceSources(options.Get(), &devices, &count))) return false;
        if (count) devices[0]->ActivateObject(IID_PPV_ARGS(&source_));
        for (UINT32 i = 0; i < count; ++i) devices[i]->Release();
        CoTaskMemFree(devices);
        if (!source_) return false;

        next_.Attach(new NextFrame);
        ComPtr<IMFMediaType> type;
        if (FAILED(options->DeleteAllItems()) ||
            FAILED(options->SetUnknown(MF_SOURCE_READER_ASYNC_CALLBACK, next_.Get())) ||
            FAILED(MFCreateSourceReaderFromMediaSource(source_.Get(), options.Get(), &reader_)) ||
            FAILED(MFCreateMediaType(&type)) ||
            FAILED(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video)) ||
            FAILED(type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_YUY2)) ||
            FAILED(reader_->SetCurrentMediaType(Video, nullptr, type.Get()))) return false;
        ComPtr<IMFMediaType> actual;
        if (FAILED(reader_->GetCurrentMediaType(Video, &actual)) ||
            FAILED(MFGetAttributeSize(actual.Get(), MF_MT_FRAME_SIZE, &width_, &height_))) return false;
        if (FAILED(actual->GetUINT32(MF_MT_DEFAULT_STRIDE, &stride_))) stride_ = width_ * 2;
        return Request();
    }

    Status Read(WebcamFrame& out) override
    {
        ComPtr<IMFSample> sample;
        bool failed = false;
        if (!next_->Take(sample, failed)) return Status::Waiting;
        if (failed || !Request()) return Status::Lost;
        if (!sample) return Status::Waiting;
        ComPtr<IMFMediaBuffer> buffer;
        BYTE* bytes = nullptr;
        DWORD size = 0;
        if (FAILED(sample->ConvertToContiguousBuffer(&buffer)) ||
            FAILED(buffer->Lock(&bytes, nullptr, &size))) return Status::Lost;
        const bool ok = out.FromYuy2({bytes, size}, width_, height_, stride_);
        buffer->Unlock();
        return ok ? Status::Frame : Status::Lost;
    }
};
} // namespace

std::unique_ptr<WebcamDevice> WebcamDevice::Open()
{
    auto camera = std::make_unique<WindowsWebcam>();
    if (!camera->Start()) return {};
    return camera;
}

#else
std::unique_ptr<WebcamDevice> WebcamDevice::Open() { return {}; }
#endif
} // namespace SagaRuntimeApp
