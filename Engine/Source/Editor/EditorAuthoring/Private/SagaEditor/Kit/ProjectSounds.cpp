// SPDX-License-Identifier: MPL-2.0
/// @file ProjectSounds.cpp
/// @brief Saga's own sounds and a creator's sound files in a project's banks.

#include "SagaEditor/Kit/ProjectSounds.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <optional>
#include <set>
#include <sstream>
#include <system_error>

namespace SagaEditor
{
namespace
{
using Json = nlohmann::ordered_json;
namespace fs = std::filesystem;

constexpr const char* kSagaBankFile = kSagaSoundBankFile;
constexpr std::uintmax_t kLargestSound = 64U * 1024U * 1024U;

std::optional<std::string> ReadText(const fs::path& path)
{
    std::ifstream input(path, std::ios::binary);
    if (!input) return std::nullopt;
    std::stringstream text;
    text << input.rdbuf();
    return input.bad() ? std::nullopt : std::optional<std::string>(text.str());
}

std::optional<Json> ReadJson(const fs::path& path)
{
    const auto text = ReadText(path);
    if (!text) return std::nullopt;
    auto json = Json::parse(*text, nullptr, false);
    if (json.is_discarded() || !json.is_object()) return std::nullopt;
    return json;
}

/// Writes next to the file, then puts it in place, so a failed write leaves the old file whole.
bool WriteText(const fs::path& path, const std::string& text)
{
    std::error_code error;
    fs::create_directories(path.parent_path(), error);
    const auto next = path.string() + ".saving";
    {
        std::ofstream output(next, std::ios::binary | std::ios::trunc);
        if (!output) return false;
        output << text;
        if (!output) return false;
    }
    fs::rename(next, path, error);
    if (error) fs::remove(next, error);
    return !error;
}

bool WriteJson(const fs::path& path, const Json& json) { return WriteText(path, json.dump(2) + "\n"); }

std::optional<fs::path> ProjectFile(const fs::path& root)
{
    std::error_code error;
    for (const auto& entry : fs::directory_iterator(root, error))
        if (entry.is_regular_file() && entry.path().extension() == ".sagaproj") return entry.path();
    return std::nullopt;
}

std::string Lower(std::string text)
{
    for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

/// The plain letter a common accented letter reads as, so "Kapı Gıcırtısı"
/// becomes "kapi-gicirtisi". Two-byte UTF-8 letters only.
const char* Plain(unsigned char first, unsigned char second)
{
    static constexpr struct { unsigned char a, b; const char* plain; } kLetters[] = {
        {0xC3, 0xA7, "c"}, {0xC3, 0x87, "c"}, {0xC4, 0x9F, "g"}, {0xC4, 0x9E, "g"},
        {0xC4, 0xB1, "i"}, {0xC4, 0xB0, "i"}, {0xC3, 0xB6, "o"}, {0xC3, 0x96, "o"},
        {0xC5, 0x9F, "s"}, {0xC5, 0x9E, "s"}, {0xC3, 0xBC, "u"}, {0xC3, 0x9C, "u"},
        {0xC3, 0xA4, "a"}, {0xC3, 0x84, "a"}, {0xC3, 0xA1, "a"}, {0xC3, 0xA0, "a"},
        {0xC3, 0xA9, "e"}, {0xC3, 0xA8, "e"}, {0xC3, 0xAD, "i"}, {0xC3, 0xB3, "o"},
        {0xC3, 0xBA, "u"}, {0xC3, 0xB1, "n"}, {0xC3, 0x9F, "ss"},
    };
    for (const auto& letter : kLetters)
        if (letter.a == first && letter.b == second) return letter.plain;
    return nullptr;
}

/// "Door Creak" becomes "door-creak": a name that is safe in a file name and in C#.
std::string SoundSlug(const std::string& name)
{
    std::string slug;
    const auto dash = [&slug]
    {
        if (!slug.empty() && slug.back() != '-') slug += '-';
    };
    for (std::size_t index = 0; index < name.size(); ++index)
    {
        const unsigned char c = static_cast<unsigned char>(name[index]);
        if (std::isalnum(c)) slug += static_cast<char>(std::tolower(c));
        else if (c >= 0xC0 && index + 1 < name.size())
        {
            if (const char* plain = Plain(c, static_cast<unsigned char>(name[index + 1]))) slug += plain;
            else dash();
            while (index + 1 < name.size() && (static_cast<unsigned char>(name[index + 1]) & 0xC0) == 0x80)
                ++index;
        }
        else dash();
        if (slug.size() >= 48) break;
    }
    while (!slug.empty() && slug.back() == '-') slug.pop_back();
    while (!slug.empty() && slug.front() == '-') slug.erase(slug.begin());
    return slug.empty() ? std::string("sound") : slug;
}

/// "EmptyProject" becomes "empty-project": the start of the bank's id.
std::string ProjectSlug(const std::string& name)
{
    std::string slug;
    for (std::size_t index = 0; index < name.size(); ++index)
    {
        const unsigned char c = static_cast<unsigned char>(name[index]);
        if (c >= 'A' && c <= 'Z')
        {
            if (index > 0 && !slug.empty() && slug.back() != '-') slug += '-';
            slug += static_cast<char>(c + 32);
        }
        else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) slug += static_cast<char>(c);
        else if (!slug.empty() && slug.back() != '-') slug += '-';
    }
    while (!slug.empty() && slug.back() == '-') slug.pop_back();
    return slug.empty() ? std::string("game") : slug;
}

/// The list `name` of the project file. A new list goes in its place by
/// name, as the project file keeps its fields in order.
Json& ArrayIn(Json& object, const char* name)
{
    if (!object.contains(name) || !object[name].is_array())
    {
        object[name] = Json::array();
        const nlohmann::json sorted = object;
        object = Json(sorted);
    }
    return object[name];
}

std::string Normal(const std::string& path)
{
    return fs::path(path).lexically_normal().generic_string();
}

/// The project file's banks: their paths, relative to the project.
std::vector<std::string> BankPaths(const Json& manifest)
{
    std::vector<std::string> paths;
    if (manifest.contains("audioBanks") && manifest["audioBanks"].is_array())
        for (const auto& bank : manifest["audioBanks"])
            if (bank.is_object() && bank.value("kind", std::string{}) == "audio-bank")
                paths.push_back(Normal(bank.value("path", std::string{})));
    return paths;
}

bool ListsBank(const Json& manifest, const std::string& path)
{
    const auto paths = BankPaths(manifest);
    return std::find(paths.begin(), paths.end(), Normal(path)) != paths.end();
}

/// Every id the project file gives, so a new bank's id is new.
bool IdTaken(const Json& manifest, const std::string& id)
{
    for (const auto& [key, value] : manifest.items())
        if (value.is_array())
            for (const auto& entry : value)
                if (entry.is_object() && entry.value("id", std::string{}) == id) return true;
    return false;
}

std::set<std::string> NamesInBank(const fs::path& path)
{
    std::set<std::string> names;
    if (const auto bank = ReadJson(path); bank && bank->contains("events") && (*bank)["events"].is_object())
        for (const auto& [name, event] : (*bank)["events"].items()) names.insert(name);
    return names;
}

std::set<std::string> SoundNamesIn(const fs::path& root, const Json& manifest)
{
    std::set<std::string> names;
    for (const auto& path : BankPaths(manifest)) names.merge(NamesInBank(root / path));
    return names;
}

bool SameBytes(const fs::path& left, const fs::path& right)
{
    std::error_code error;
    if (fs::file_size(left, error) != fs::file_size(right, error) || error) return false;
    const auto a = ReadText(left);
    const auto b = ReadText(right);
    return a && b && *a == *b;
}
} // namespace

bool IsSoundFile(const fs::path& file)
{
    const auto ext = Lower(file.extension().string());
    return ext == ".wav" || ext == ".ogg" || ext == ".flac" || ext == ".mp3";
}

std::vector<std::string> ProjectSoundNames(const fs::path& projectRoot)
{
    const auto manifestPath = ProjectFile(projectRoot);
    if (!manifestPath) return {};
    const auto manifest = ReadJson(*manifestPath);
    if (!manifest) return {};
    const auto names = SoundNamesIn(projectRoot, *manifest);
    return {names.begin(), names.end()};
}

std::vector<std::string> SoundNamesOfBank(const fs::path& bank)
{
    const auto names = NamesInBank(bank);
    return {names.begin(), names.end()};
}

std::optional<fs::path> ProjectSoundBankWith(const fs::path& projectRoot, const std::string& name)
{
    const auto manifestPath = ProjectFile(projectRoot);
    if (!manifestPath) return std::nullopt;
    const auto manifest = ReadJson(*manifestPath);
    if (!manifest) return std::nullopt;
    for (const auto& path : BankPaths(*manifest))
        if (NamesInBank(projectRoot / path).contains(name)) return projectRoot / path;
    return std::nullopt;
}

SoundAdded AddSoundFile(const fs::path& projectRoot, const fs::path& file)
{
    SoundAdded result;
    const auto fail = [&result](std::string why)
    {
        result.failure = std::move(why);
        return result;
    };
    if (!IsSoundFile(file)) return fail("Saga plays .wav, .ogg, .flac and .mp3 sound files.");
    std::error_code error;
    const auto size = fs::file_size(file, error);
    if (error || !fs::is_regular_file(file, error)) return fail("The sound file could not be read.");
    if (size == 0) return fail("The sound file is empty.");
    if (size > kLargestSound) return fail("The sound file is larger than 64 MB.");
    const auto manifestPath = ProjectFile(projectRoot);
    if (!manifestPath) return fail("The project file could not be found.");
    auto manifest = ReadJson(*manifestPath);
    if (!manifest) return fail("The project file could not be read.");

    const fs::path bankPath = projectRoot / kProjectSoundBank;
    auto bank = fs::exists(bankPath, error) ? ReadJson(bankPath) : std::optional<Json>(Json::object());
    if (!bank) return fail("The project's sound list " + std::string(kProjectSoundBank) + " could not be read.");
    if (!bank->contains("version")) (*bank)["version"] = 1;
    if (!bank->contains("events") || !(*bank)["events"].is_object()) (*bank)["events"] = Json::object();
    auto& events = (*bank)["events"];

    const auto ext = Lower(file.extension().string());
    const auto base = SoundSlug(file.stem().string());
    const fs::path folder = projectRoot / kProjectSoundFolder;
    auto taken = SoundNamesIn(projectRoot, *manifest);
    for (const auto& [name, event] : events.items()) taken.insert(name);

    // The same file added again plays by the name it already has.
    for (int attempt = 1; attempt < 1000; ++attempt)
    {
        const auto name = attempt == 1 ? base : base + "-" + std::to_string(attempt);
        const auto clip = name + ext;
        const auto target = folder / clip;
        const bool exists = fs::exists(target, error);
        if (exists && SameBytes(target, file) && events.contains(name) && ListsBank(*manifest, kProjectSoundBank))
        {
            result.name = name;
            result.note = "The sound \"" + name + "\" is already in the game.";
            return result;
        }
        if (exists || taken.contains(name)) continue;

        fs::create_directories(folder, error);
        fs::copy_file(file, target, error);
        if (error) return fail("The sound file could not be copied into the project.");
        events[name] = Json{{"clips", Json::array({clip})}, {"gain", 0.8}};
        if (!WriteJson(bankPath, *bank))
        {
            fs::remove(target, error);
            return fail("The project's sound list could not be written.");
        }
        if (!ListsBank(*manifest, kProjectSoundBank))
        {
            auto id = ProjectSlug(manifestPath->stem().string()) + ".sounds";
            for (int n = 2; IdTaken(*manifest, id); ++n)
                id = ProjectSlug(manifestPath->stem().string()) + ".sounds-" + std::to_string(n);
            ArrayIn(*manifest, "audioBanks").push_back(
                Json{{"id", id}, {"kind", "audio-bank"}, {"path", kProjectSoundBank}});
            if (!WriteJson(*manifestPath, *manifest))
            {
                events.erase(name);
                (void)WriteJson(bankPath, *bank);
                fs::remove(target, error);
                return fail("The project file could not be written.");
            }
        }
        result.name = name;
        result.note = "The sound \"" + name + "\" is in the game. Play it with the block "
            "play the sound, or with PlaySound(\"" + name + "\") in C#.";
        return result;
    }
    return fail("The project has too many sounds of that name.");
}

std::string AddSagaSounds(const fs::path& projectRoot, const fs::path& sagaSounds)
{
    std::error_code error;
    const auto manifestPath = ProjectFile(projectRoot);
    if (!manifestPath) return "The project file could not be found.";
    auto manifest = ReadJson(*manifestPath);
    if (!manifest) return "The project file could not be read.";
    const std::string bankRelative = std::string(kSagaSoundFolder) + "/" + kSagaBankFile;
    const fs::path folder = projectRoot / kSagaSoundFolder;
    auto source = ReadJson(sagaSounds / kSagaBankFile);
    if (!source || !source->contains("events") || !(*source)["events"].is_object())
        return "Saga's sounds were not found next to the editor.";
    // A project that has Saga's sounds keeps its copy, and gets the sounds a
    // newer Saga added to it.
    std::optional<Json> kept;
    if (ListsBank(*manifest, bankRelative) && fs::exists(folder / kSagaBankFile, error))
    {
        kept = ReadJson(folder / kSagaBankFile);
        if (kept && kept->contains("events") && (*kept)["events"].is_object())
        {
            bool missing = false;
            for (const auto& [name, event] : (*source)["events"].items())
                if (!(*kept)["events"].contains(name)) missing = true;
            if (!missing) return {};
            for (const auto& [name, event] : (*kept)["events"].items()) (*source)["events"][name] = event;
        }
        else kept.reset();
    }
    // Another bank may already use a Saga sound's name; the project keeps its own.
    std::set<std::string> taken;
    {
        auto others = *manifest;
        if (kept && others.contains("audioBanks") && others["audioBanks"].is_array())
        {
            auto& banks = others["audioBanks"];
            banks.erase(std::remove_if(banks.begin(), banks.end(), [&](const Json& bank)
                { return bank.is_object() && Normal(bank.value("path", std::string{})) == Normal(bankRelative); }),
                banks.end());
        }
        taken = SoundNamesIn(projectRoot, others);
    }
    std::vector<std::string> clips;
    for (const auto& [name, event] : (*source)["events"].items())
    {
        if (taken.contains(name)) return "The project already has a sound named " + name + ".";
        if (event.contains("clips") && event["clips"].is_array())
            for (const auto& clip : event["clips"])
                if (clip.is_string()) clips.push_back(clip.get<std::string>());
    }
    std::sort(clips.begin(), clips.end());
    clips.erase(std::unique(clips.begin(), clips.end()), clips.end());

    fs::create_directories(folder, error);
    std::vector<fs::path> copied;
    const auto undo = [&]
    {
        for (const auto& path : copied) fs::remove(path, error);
    };
    for (const auto& clip : clips)
    {
        const auto from = sagaSounds / clip;
        const auto to = folder / clip;
        if (fs::path(clip).has_parent_path() || !IsSoundFile(clip))
        {
            undo();
            return "Saga's sound list names " + clip + ", which is not a sound file beside it.";
        }
        // A clip the project has already stays, even one the creator changed.
        if (fs::exists(to, error)) continue;
        if (!fs::is_regular_file(from, error))
        {
            undo();
            return "Saga's sound " + clip + " is missing.";
        }
        fs::copy_file(from, to, error);
        if (error)
        {
            undo();
            return "Saga's sounds could not be copied into the project.";
        }
        copied.push_back(to);
    }
    if (!WriteJson(folder / kSagaBankFile, *source))
    {
        undo();
        return "Saga's sound list could not be written.";
    }
    if (!ListsBank(*manifest, bankRelative))
    {
        auto id = std::string(kSagaSoundBankId);
        for (int n = 2; IdTaken(*manifest, id); ++n) id = std::string(kSagaSoundBankId) + "-" + std::to_string(n);
        ArrayIn(*manifest, "audioBanks").push_back(
            Json{{"id", id}, {"kind", "audio-bank"}, {"path", bankRelative}});
        if (!WriteJson(*manifestPath, *manifest))
        {
            undo();
            fs::remove(folder / kSagaBankFile, error);
            return "The project file could not be written.";
        }
    }
    return {};
}

bool PlaysSagaSound(const std::string& source)
{
    // A setting that names one of Saga's sounds, such as Music = "saga.music",
    // played with PlaySound(Music) or Sound.Play(Music).
    static constexpr const char* kNames[] = {"click", "coin", "hurt", "jump", "key", "lose",
                                             "music", "pop", "step", "whoosh", "win"};
    static constexpr const char* kCalls[] = {"PlaySound(", "Sound.Play(", "Audio.PlayMusic(", "Audio.PlayHere(",
                                             "Audio.PlayVaried(", "Audio.PlaySpeech(", "Mixer.Play("};
    if (std::any_of(std::begin(kCalls), std::end(kCalls),
            [&source](const char* call) { return source.find(call) != std::string::npos; }))
        for (const char* name : kNames)
            if (source.find(std::string("\"") + kSagaSoundPrefix + name + "\"") != std::string::npos) return true;
    // PlaySound("saga.coin"), or a choice of sounds in the same call.
    for (const std::string call : kCalls)
        for (auto at = source.find(call); at != std::string::npos; at = source.find(call, at + 1))
        {
            const auto end = source.find_first_of(";\n", at);
            const auto quoted = source.find(std::string("\"") + kSagaSoundPrefix, at);
            if (quoted != std::string::npos && (end == std::string::npos || quoted < end)) return true;
        }
    return false;
}

} // namespace SagaEditor
