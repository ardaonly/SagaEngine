// SPDX-License-Identifier: MPL-2.0
#include "SoundPreview.h"

#include "SagaEngine/Audio/AudioEngine.h"
#include "SagaEngine/Core/Platform/ProcessPaths.h"

#include <QTimer>

#include <system_error>
#include <utility>

namespace SagaEditor
{
namespace Audio = SagaEngine::Audio;
namespace fs = std::filesystem;

struct SoundPreview::Impl
{
    Audio::AudioEngine engine;
    bool started = false;
    fs::path bank;
    fs::file_time_type bankTime{};
    std::string playing;
    Audio::AudioPlayId play = Audio::AudioPlayId::kInvalid;
    bool waiting = false; ///< The bank is still being read.
    std::function<void(const QString&)> changed;
    QTimer watch;

    Impl()
    {
        watch.setInterval(40);
        QObject::connect(&watch, &QTimer::timeout, &watch, [this] { Look(); });
    }

    void Tell(const QString& problem = {})
    {
        if (changed) changed(problem);
    }

    void End(const QString& problem = {})
    {
        watch.stop();
        if (play != Audio::AudioPlayId::kInvalid) engine.Stop(play);
        play = Audio::AudioPlayId::kInvalid;
        waiting = false;
        const bool was = !std::exchange(playing, {}).empty();
        if (was || !problem.isEmpty()) Tell(problem);
    }

    void StartPlaying()
    {
        waiting = false;
        play = engine.Play(playing.c_str());
        if (play == Audio::AudioPlayId::kInvalid) End(QStringLiteral("This sound could not be played."));
    }

    /// Waits for the bank, then for the end of the sound.
    void Look()
    {
        if (waiting)
        {
            switch (engine.PollBank())
            {
            case Audio::BankStatus::Loading: return;
            case Audio::BankStatus::Ready: StartPlaying(); return;
            default:
                bank.clear();
                End(QStringLiteral("This sound's file could not be read."));
                return;
            }
        }
        if (engine.State(play) == Audio::PlaybackState::Finished) End();
    }
};

SoundPreview::SoundPreview() : impl_(std::make_unique<Impl>()) {}

SoundPreview::~SoundPreview()
{
    impl_->changed = {};
    impl_->End();
    if (impl_->started) impl_->engine.Shutdown();
}

void SoundPreview::Play(const fs::path& bank, const std::string& name)
{
    auto& impl = *impl_;
    if (!impl.started)
    {
        if (!impl.engine.Initialize())
        {
            impl.Tell(QStringLiteral("No sound device could be opened."));
            return;
        }
        impl.started = true;
    }
    if (impl.play != Audio::AudioPlayId::kInvalid) impl.engine.Stop(impl.play);
    impl.play = Audio::AudioPlayId::kInvalid;
    impl.playing = name;
    std::error_code error;
    const auto time = fs::last_write_time(bank, error);
    // A sound added since goes into the same file, which is then read again.
    if (bank != impl.bank || time != impl.bankTime)
    {
        if (!impl.bank.empty()) impl.engine.UnloadBank(SagaEngine::Core::PathToUtf8(impl.bank).c_str());
        impl.bank = bank;
        impl.bankTime = time;
        if (!impl.engine.LoadBankAsync(SagaEngine::Core::PathToUtf8(bank).c_str()))
        {
            impl.bank.clear();
            impl.End(QStringLiteral("This sound's file could not be read."));
            return;
        }
        impl.waiting = true;
    }
    impl.watch.start();
    impl.Tell();
    if (!impl.waiting) impl.StartPlaying();
}

void SoundPreview::Stop() { impl_->End(); }
const std::string& SoundPreview::Playing() const noexcept { return impl_->playing; }
void SoundPreview::SetChanged(std::function<void(const QString&)> changed) { impl_->changed = std::move(changed); }

} // namespace SagaEditor
