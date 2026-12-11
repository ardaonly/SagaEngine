// SPDX-License-Identifier: MPL-2.0
#include "MiniaudioPlayback.h"

#include <miniaudio.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <stdexcept>

namespace SagaEngine::Audio
{
namespace fs = std::filesystem;
namespace
{
using Json = nlohmann::json;
struct SoundDeleter
{
    void operator()(ma_sound* s) const noexcept { ma_sound_uninit(s); delete s; }
};
using Sound = std::unique_ptr<ma_sound, SoundDeleter>;
enum Bus : unsigned { Effects, Music, Voice, BusCount };

struct Clip
{
    fs::path file;
    Sound resident;
};
struct Cue
{
    std::vector<Clip> clips;
    std::size_t next = 0;
    std::string selector;
    std::map<std::string, std::size_t> choices;
    Bus bus = Effects;
    unsigned priority = 1;
    float gain = 1;
    bool spatial = false, loop = false;
};
using Bank = std::map<std::string, Cue>;
struct DecoderDeleter
{
    void operator()(ma_decoder* d) const noexcept { ma_decoder_uninit(d); delete d; }
};
using Decoder = std::unique_ptr<ma_decoder, DecoderDeleter>;

struct Playing
{
    // Destruction order: detach the sound before releasing its data source.
    Decoder offlineStream;
    Sound sound;
    AudioObjectId owner;
    fs::path bank;
    unsigned priority;
};
struct Object
{
    AudioTransform transform;
    std::map<std::string, std::string> switches;
};

void Check(ma_result result, const std::string& operation)
{
    if (result != MA_SUCCESS)
        throw std::runtime_error(operation + ": " + ma_result_description(result));
}

std::string Utf8(const fs::path& path)
{
    const auto u8 = path.u8string();
    return {u8.begin(), u8.end()};
}

ma_result OpenFile(ma_engine* engine, const fs::path& path, ma_uint32 flags,
                   ma_sound_group* group, ma_sound* out)
{
#ifdef _WIN32
    return ma_sound_init_from_file_w(engine, path.c_str(), flags, group, nullptr, out);
#else
    return ma_sound_init_from_file(engine, path.c_str(), flags, group, nullptr, out);
#endif
}

fs::path ResolveClip(const fs::path& directory, const std::string& name)
{
    const auto relative = fs::u8path(name);
    if (relative.empty() || relative.has_root_path())
        throw std::runtime_error("Expected a bank-relative clip path: " + name);
    const auto file = fs::canonical(directory / relative);
    const auto local = file.lexically_relative(directory);
    if (local.empty() || *local.begin() == ".." || !fs::is_regular_file(file))
        throw std::runtime_error("Clip outside bank or not a file: " + name);
    return file;
}

Bus ParseBus(const std::string& name)
{
    if (name == "effects") return Effects;
    if (name == "music") return Music;
    if (name == "voice") return Voice;
    throw std::runtime_error("Unknown bus: " + name);
}

Cue ReadCue(ma_engine& engine, const fs::path& directory, const Json& j)
{
    Cue cue;
    cue.bus = ParseBus(j.value("bus", std::string("effects")));
    cue.gain = j.value("gain", 1.f);
    const int priority = j.value("priority", 1);
    if (!std::isfinite(cue.gain) || cue.gain < 0 || priority < 0 || priority > 3)
        throw std::runtime_error("Invalid gain or priority");
    cue.priority = static_cast<unsigned>(priority);
    cue.loop = j.value("loop", false);
    cue.spatial = j.value("spatial", false);
    const bool stream = j.value("stream", false);
    const auto paths = j.at("clips").get<std::vector<std::string>>();
    if (paths.empty()) throw std::runtime_error("Event has no clips");
    for (const auto& name : paths)
    {
        Clip clip{ResolveClip(directory, name), {}};
        if (!stream)
        {
            auto source = std::make_unique<ma_sound>();
            Check(OpenFile(&engine, clip.file, MA_SOUND_FLAG_DECODE | MA_SOUND_FLAG_NO_DEFAULT_ATTACHMENT,
                           nullptr, source.get()), "Decode " + name);
            clip.resident.reset(source.release());
        }
        cue.clips.push_back(std::move(clip));
    }
    cue.selector = j.value("selector", std::string{});
    if (j.contains("choices"))
    {
        cue.choices = j.at("choices").get<decltype(cue.choices)>();
        if (cue.selector.empty()) throw std::runtime_error("choices requires selector");
        for (const auto& choice : cue.choices)
            if (choice.second >= cue.clips.size()) throw std::runtime_error("Invalid clip index");
    }
    return cue;
}

AudioPlayId NextId()
{
    static std::atomic<std::uint64_t> next{1};
    const auto id = next.fetch_add(1, std::memory_order_relaxed);
    return id <= UINT32_MAX ? static_cast<AudioPlayId>(id) : AudioPlayId::kInvalid;
}
} // namespace

struct MiniaudioPlayback::Impl
{
    explicit Impl(bool renderOffline) : offline(renderOffline) {}
    mutable std::mutex mutex;
    const bool offline;
    ma_engine engine{};
    ma_sound_group buses[BusCount]{};
    unsigned busCount = 0;
    bool ready = false;
    std::map<fs::path, Bank> banks;
    std::map<AudioPlayId, Playing> voices;
    std::map<AudioObjectId, Object> objects;
    std::map<std::string, std::string> states;
    std::string error;

    void Close()
    {
        voices.clear();
        banks.clear();
        objects.clear();
        states.clear();
        while (busCount) ma_sound_group_uninit(&buses[--busCount]);
        if (ready) ma_engine_uninit(&engine);
        ready = false;
    }
    void Collect()
    {
        std::erase_if(voices, [](const auto& v) { return !ma_sound_is_playing(v.second.sound.get()); });
    }
};

MiniaudioPlayback::MiniaudioPlayback(bool offline) : m(std::make_unique<Impl>(offline)) {}
MiniaudioPlayback::~MiniaudioPlayback() { Shutdown(); }

bool MiniaudioPlayback::Initialize()
{
    std::lock_guard lock(m->mutex);
    if (m->ready) return true;
    auto config = ma_engine_config_init();
    config.noDevice = m->offline;
    config.channels = 2;
    config.sampleRate = 48000;
    try
    {
        Check(ma_engine_init(&config, &m->engine), "Initialize stereo output");
        m->ready = true;
        for (; m->busCount < BusCount; ++m->busCount)
            Check(ma_sound_group_init(&m->engine, MA_SOUND_FLAG_NO_SPATIALIZATION,
                    nullptr, &m->buses[m->busCount]), "Create mix bus");
        m->error.clear();
        return true;
    }
    catch (const std::exception& e) { m->error = e.what(); m->Close(); return false; }
}
void MiniaudioPlayback::Shutdown() { std::lock_guard lock(m->mutex); m->Close(); }
void MiniaudioPlayback::RenderAudio() { std::lock_guard lock(m->mutex); m->Collect(); }
std::string MiniaudioPlayback::OutputName() const
{
    std::lock_guard lock(m->mutex);
    if (!m->ready) return {};
    if (m->offline) return "Offline stereo PCM";
    auto* device = ma_engine_get_device(&m->engine);
    if (!device) return {};
    char name[512]{};
    const char* driver = ma_get_backend_name(device->pContext->backend);
    if (ma_device_get_name(device, ma_device_type_playback, name, sizeof(name), nullptr) != MA_SUCCESS)
        return driver;
    return std::string(driver) + " / " + name;
}
std::string MiniaudioPlayback::LastError() const { std::lock_guard lock(m->mutex); return m->error; }

bool MiniaudioPlayback::LoadBank(const char* filename)
{
    std::lock_guard lock(m->mutex);
    if (!m->ready || !filename) return false;
    try
    {
        const auto path = fs::canonical(fs::u8path(filename));
        std::ifstream input(path);
        const auto j = Json::parse(input);
        if (j.at("version") != 1 || !j.at("events").is_object() || j.at("events").empty())
            throw std::runtime_error("Expected a version 1 bank with named events");
        Bank bank;
        for (const auto& [name, def] : j.at("events").items())
        {
            if (name.empty()) throw std::runtime_error("Empty event name");
            for (const auto& [other, entries] : m->banks)
                if (other != path && entries.contains(name)) throw std::runtime_error("Duplicate event: " + name);
            bank.emplace(name, ReadCue(m->engine, path.parent_path(), def));
        }
        m->banks.insert_or_assign(path, std::move(bank));
        m->error.clear();
        return true;
    }
    catch (const std::exception& e) { m->error = e.what(); return false; }
}

void MiniaudioPlayback::UnloadBank(const char* filename)
{
    std::lock_guard lock(m->mutex);
    if (!filename) return;
    std::error_code ec;
    auto path = fs::weakly_canonical(fs::u8path(filename), ec);
    if (ec) return;
    std::erase_if(m->voices, [&](const auto& v) { return v.second.bank == path; });
    m->banks.erase(path);
}

AudioPlayId MiniaudioPlayback::PostEvent(const char* name, AudioObjectId owner)
{
    std::lock_guard lock(m->mutex);
    if (!m->ready || !name) return AudioPlayId::kInvalid;
    m->Collect();
    for (auto& [path, bank] : m->banks)
    {
        auto found = bank.find(name);
        if (found == bank.end()) continue;
        auto& cue = found->second;
        auto victim = m->voices.end();
        if (m->voices.size() >= kMaxConcurrentVoices)
        {
            victim = std::min_element(m->voices.begin(), m->voices.end(), [](const auto& a, const auto& b) {
                return a.second.priority < b.second.priority;
            });
            if (victim->second.priority >= cue.priority)
            { m->error = "Voice budget exhausted"; return AudioPlayId::kInvalid; }
        }
        auto object = m->objects.find(owner);
        auto index = cue.next;
        if (!cue.selector.empty())
        {
            const std::string* value = nullptr;
            if (auto state = m->states.find(cue.selector); state != m->states.end()) value = &state->second;
            if (object != m->objects.end())
            {
                auto sw = object->second.switches.find(cue.selector);
                if (sw != object->second.switches.end()) value = &sw->second;
            }
            if (value && cue.choices.contains(*value)) index = cue.choices.at(*value);
        }
        const auto& clip = cue.clips[index];
        ma_uint32 flags = cue.spatial ? 0 : MA_SOUND_FLAG_NO_SPATIALIZATION;
        auto raw = std::make_unique<ma_sound>();
        auto* group = &m->buses[cue.bus];
        Decoder decoder;
        ma_result result;
        if (clip.resident)
            result = ma_sound_init_copy(&m->engine, clip.resident.get(), flags, group, raw.get());
        else if (m->offline)
        {
            // Offline rendering can run faster than a streaming worker. Pull from
            // the decoder synchronously to avoid baking worker underruns into WAVs.
            auto pending = std::make_unique<ma_decoder>();
#ifdef _WIN32
            result = ma_decoder_init_file_w(clip.file.c_str(), nullptr, pending.get());
#else
            result = ma_decoder_init_file(clip.file.c_str(), nullptr, pending.get());
#endif
            if (result == MA_SUCCESS)
            {
                decoder.reset(pending.release());
                result = ma_sound_init_from_data_source(&m->engine, decoder.get(), flags, group, raw.get());
            }
        }
        else
            result = OpenFile(&m->engine, clip.file, flags | MA_SOUND_FLAG_STREAM, group, raw.get());
        if (result != MA_SUCCESS)
        { m->error = Utf8(clip.file) + ": " + ma_result_description(result); return AudioPlayId::kInvalid; }
        Sound sound(raw.release());
        ma_sound_set_volume(sound.get(), cue.gain);
        ma_sound_set_looping(sound.get(), cue.loop);
        if (object != m->objects.end())
        {
            const auto& p = object->second.transform.position;
            ma_sound_set_position(sound.get(), p.x, p.y, p.z);
        }
        const auto id = NextId();
        if (id == AudioPlayId::kInvalid) { m->error = "Play ID exhausted"; return id; }
        result = ma_sound_start(sound.get());
        if (result != MA_SUCCESS)
        { m->error = ma_result_description(result); return AudioPlayId::kInvalid; }
        m->voices.emplace(id, Playing{std::move(decoder), std::move(sound), owner, path, cue.priority});
        if (victim != m->voices.end()) m->voices.erase(victim);
        cue.next = (index + 1) % cue.clips.size();
        m->error.clear();
        return id;
    }
    m->error = std::string("Unknown audio event: ") + name;
    return AudioPlayId::kInvalid;
}
void MiniaudioPlayback::StopEvent(AudioPlayId id) { std::lock_guard lock(m->mutex); m->voices.erase(id); }
void MiniaudioPlayback::StopAll(AudioObjectId id)
{
    std::lock_guard lock(m->mutex);
    std::erase_if(m->voices, [&](const auto& v) { return v.second.owner == id; });
}
bool MiniaudioPlayback::IsPlaying(AudioPlayId id)
{
    std::lock_guard lock(m->mutex);
    auto it = m->voices.find(id);
    return it != m->voices.end() && ma_sound_is_playing(it->second.sound.get());
}
bool MiniaudioPlayback::FadeOut(AudioPlayId id, std::uint32_t ms)
{
    std::lock_guard lock(m->mutex);
    auto it = m->voices.find(id);
    if (it == m->voices.end()) return false;
    if (!ms) { m->voices.erase(it); return true; }
    return ma_sound_stop_with_fade_in_milliseconds(it->second.sound.get(), ms) == MA_SUCCESS;
}
bool MiniaudioPlayback::RenderOffline(std::span<float> stereo)
{
    std::lock_guard lock(m->mutex);
    if (!m->ready || !m->offline || stereo.size() % 2) return false;
    if (stereo.empty()) return true;
    ma_uint64 frames = 0;
    const auto result = ma_engine_read_pcm_frames(&m->engine, stereo.data(), stereo.size()/2, &frames);
    return result == MA_SUCCESS && frames == stereo.size()/2;
}
void MiniaudioPlayback::RegisterGameObject(AudioObjectId id)
{
    std::lock_guard lock(m->mutex); m->objects.try_emplace(id);
}
void MiniaudioPlayback::UnregisterGameObject(AudioObjectId id)
{
    std::lock_guard lock(m->mutex); m->objects.erase(id);
}
void MiniaudioPlayback::SetObjectTransform(AudioObjectId id, const AudioTransform& t)
{
    std::lock_guard lock(m->mutex);
    m->objects[id].transform = t;
    for (auto& [_, v] : m->voices)
        if (v.owner == id) ma_sound_set_position(v.sound.get(), t.position.x, t.position.y, t.position.z);
}
void MiniaudioPlayback::SetListenerTransform(const AudioTransform& t)
{
    std::lock_guard lock(m->mutex);
    if (!m->ready) return;
    ma_engine_listener_set_position(&m->engine, 0, t.position.x, t.position.y, t.position.z);
    ma_engine_listener_set_direction(&m->engine, 0, t.forward.x, t.forward.y, t.forward.z);
    ma_engine_listener_set_world_up(&m->engine, 0, t.up.x, t.up.y, t.up.z);
}
void MiniaudioPlayback::SetRTPC(AudioObjectId obj, const char* key, float value)
{
    if (obj != AudioObjectId::kInvalid || !key || !std::isfinite(value) || value < 0) return;
    std::lock_guard lock(m->mutex);
    if (!m->ready) return;
    const std::string_view name(key);
    if (name == "MasterVolume") ma_engine_set_volume(&m->engine, value);
    else if (name == "EffectsVolume") ma_sound_group_set_volume(&m->buses[Effects], value);
    else if (name == "MusicVolume") ma_sound_group_set_volume(&m->buses[Music], value);
    else if (name == "VoiceVolume") ma_sound_group_set_volume(&m->buses[Voice], value);
}
void MiniaudioPlayback::SetSwitch(AudioObjectId id, const char* key, const char* value)
{
    if (!key || !value) return;
    std::lock_guard lock(m->mutex); m->objects[id].switches[key] = value;
}
void MiniaudioPlayback::SetState(const char* key, const char* value)
{
    if (!key || !value) return;
    std::lock_guard lock(m->mutex); m->states[key] = value;
}
} // namespace SagaEngine::Audio
