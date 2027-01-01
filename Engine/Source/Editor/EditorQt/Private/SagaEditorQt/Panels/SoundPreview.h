// SPDX-License-Identifier: MPL-2.0
/// @file SoundPreview.h
/// @brief Plays one of a project's sounds in the editor, as the game would
///        play it, so a creator hears it before picking it.

#pragma once

#include <QString>

#include <filesystem>
#include <functional>
#include <memory>
#include <string>

namespace SagaEditor
{

/// The sound device is open only while this exists.
class SoundPreview final
{
public:
    SoundPreview();
    ~SoundPreview();
    SoundPreview(const SoundPreview&) = delete;
    SoundPreview& operator=(const SoundPreview&) = delete;

    /// Plays the sound `name` of a bank file, in place of the one playing.
    /// The bank is read in the background, so the sound starts a little
    /// later the first time.
    void Play(const std::filesystem::path& bank, const std::string& name);
    void Stop();
    /// The name that plays or is about to; empty when nothing does.
    [[nodiscard]] const std::string& Playing() const noexcept;
    /// Called when Playing() changes, and with why a sound could not be played.
    void SetChanged(std::function<void(const QString& problem)> changed);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace SagaEditor
