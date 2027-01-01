// SPDX-License-Identifier: MPL-2.0
/// @file ProjectSounds.h
/// @brief The sounds a game can play: Saga's own short sounds, and sound
///        files a creator adds, each kept in one of the project's sound banks.

#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace SagaEditor
{

/// Where a sound file a creator adds goes, and the bank that names it.
inline constexpr const char* kProjectSoundFolder = "Content/Audio";
inline constexpr const char* kProjectSoundBank = "Content/Audio/sounds.bank.json";
/// Where Saga's own sounds are kept in a project, and the bank's id there.
inline constexpr const char* kSagaSoundFolder = "Content/Audio/Saga";
inline constexpr const char* kSagaSoundBankId = "saga.sounds";
inline constexpr const char* kSagaSoundBankFile = "saga.bank.json";
/// The start of every Saga sound's name: "saga.coin", "saga.win".
inline constexpr const char* kSagaSoundPrefix = "saga.";

/// The sound files Saga reads: .wav, .ogg, .flac and .mp3.
[[nodiscard]] bool IsSoundFile(const std::filesystem::path& file);

/// The names of the sounds the project's banks hold, in order, so a block
/// or a script can play them by name.
[[nodiscard]] std::vector<std::string> ProjectSoundNames(const std::filesystem::path& projectRoot);

/// The names of the sounds one bank file holds; none when it can't be read.
[[nodiscard]] std::vector<std::string> SoundNamesOfBank(const std::filesystem::path& bank);

/// The project's bank file that holds the sound `name`.
[[nodiscard]] std::optional<std::filesystem::path> ProjectSoundBankWith(const std::filesystem::path& projectRoot,
                                                                        const std::string& name);

/// What adding a sound file did.
struct SoundAdded
{
    std::string name;    ///< The sound's name to play it by: "door-creak".
    std::string note;    ///< What to do with it, for the creator.
    std::string failure; ///< Why nothing was added.
};

/// Copies a sound file into the project's Content/Audio folder and names it
/// in the project's own sound bank, making the bank, and listing it in the
/// project file, when the project has none. The sound is named after the
/// file: "Door Creak.wav" plays as "door-creak". A file that is already
/// there with the same bytes is used again; another file of that name gets
/// a new one. Nothing changes when it fails.
[[nodiscard]] SoundAdded AddSoundFile(const std::filesystem::path& projectRoot,
                                      const std::filesystem::path& file);

/// Copies Saga's own sounds from `sagaSounds` (the folder that holds
/// saga.bank.json and its clips) into the project's Content/Audio/Saga
/// folder once, and lists the bank in the project file. A project that has
/// them already is left as it is. Empty on success, otherwise why not.
[[nodiscard]] std::string AddSagaSounds(const std::filesystem::path& projectRoot,
                                        const std::filesystem::path& sagaSounds);

/// Whether a C# text plays one of Saga's own sounds, as PlaySound("saga.coin") does.
[[nodiscard]] bool PlaysSagaSound(const std::string& source);

} // namespace SagaEditor
