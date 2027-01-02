// SPDX-License-Identifier: MPL-2.0
#include "MiniaudioPlayback.h"
#include "MasterOutput.h"
#include "CueVariation.h"
#include "SagaEngine/Core/Platform/ProcessPaths.h"

#include <nlohmann/json.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <map>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

namespace SagaEngine::Audio
{
namespace fs = std::filesystem;
namespace
{
using Json = nlohmann::json;
enum Bus { Effects, Music, Voice, UI, BusCount }; // In AudioBus order.

void Check(ma_result result, const std::string& operation)
{
    if (result != MA_SUCCESS)
        throw std::runtime_error(operation + ": " + ma_result_description(result));
}

using SagaEngine::Core::PathFromUtf8;
using SagaEngine::Core::PathToUtf8;

// Reserve before allocating. Old generations remain charged while in use.
struct Reservation
{
    std::atomic<std::uint64_t>& used;
    const std::uint64_t size;
    Reservation(std::atomic<std::uint64_t>& counter, std::uint64_t amount, std::uint64_t limit)
        : used(counter), size(amount)
    {
        auto n = used.load();
        do
        {
            if (n > limit || amount > limit - n)
                throw std::runtime_error("Audio memory or stream budget exhausted");
        } while (!used.compare_exchange_weak(n, n + amount));
    }
    Reservation(const Reservation&) = delete;
    ~Reservation() { used.fetch_sub(size); }
};

struct Samples
{
    Reservation charge;
    std::vector<float> data;
    ma_uint32 channels;
    Samples(std::atomic<std::uint64_t>& used, std::uint64_t limit, ma_uint64 frames, ma_uint32 ch)
        : charge(used, frames * ch * sizeof(float), limit), data(size_t(frames * ch)), channels(ch) {}
    ma_uint64 Frames() const { return data.size() / channels; }
};

struct Decoder
{
    ma_decoder value{};
    explicit Decoder(const fs::path& file)
    {
        auto config = ma_decoder_config_init(ma_format_f32, 0, 48000);
#ifdef _WIN32
        Check(ma_decoder_init_file_w(file.c_str(), &config, &value), PathToUtf8(file));
#else
        Check(ma_decoder_init_file(file.c_str(), &config, &value), PathToUtf8(file));
#endif
    }
    ~Decoder() { ma_decoder_uninit(&value); }
};

// Stable storage for miniaudio nodes and the borrowed data source.
struct Node
{
    std::unique_ptr<Reservation> stream;
    std::unique_ptr<Decoder> decoder;
    ma_audio_buffer_ref buffer{};
    ma_sound sound{};
    bool initialized{}, buffered{};
    ~Node()
    {
        if (initialized) ma_sound_uninit(&sound);
        if (buffered) ma_audio_buffer_ref_uninit(&buffer);
    }
};

struct Clip
{
    fs::path file;
    std::shared_ptr<Samples> samples;
    std::unique_ptr<Node> primed;
};
struct Cue
{
    std::vector<Clip> clips;
    std::unique_ptr<Detail::Variation> variation;
    std::size_t next{};
    std::string selector;
    std::map<std::string, std::size_t> choices;
    Bus bus = Effects;
    unsigned priority = 1;
    float gain = 1;
    bool spatial{}, loop{}, virtualize{};
};
using Bank = std::map<std::string, Cue>;

struct Playing
{
    AudioObjectId owner{};
    fs::path bank;
    unsigned priority{};
    Bus bus{};
    float baseGain{};
    std::optional<MiniaudioPlayback::Placement> placement;
    VoiceInfo info;
    Detail::Modulation modulation;
    double fraction{};
    bool spatial{}, loop{}, virtualize{};
    // What the game asked of this voice, on top of its event.
    float level = 1, rate = 1, range = 0;
    ma_uint64 fadeIn{};
    ma_uint64 settled{}; // When the last change of level arrives.
    bool heldByAll{};    // PauseAll paused it, so ResumeAll goes on with it.
    PlaybackState state = PlaybackState::Playing;
    ma_uint64 start{}, cursor{}, since{}, end{};
    std::shared_ptr<Samples> samples;
    std::unique_ptr<Node> node;
};
struct Object
{
    Detail::Parameters parameters;
    AudioTransform transform;
    std::map<std::string, std::string> switches;
};

fs::path ResolveClip(const fs::path& directory, const std::string& name)
{
    const auto relative = PathFromUtf8(name);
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
    if (name == "ui") return UI;
    throw std::runtime_error("Unknown bus: " + name);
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
    Impl(bool noDevice, PlaybackConfig config) : offline(noDevice), limits(config) {}
    mutable std::mutex mutex;
    const bool offline;
    const PlaybackConfig limits;
    MasterOutput output;
    ma_engine engine{};
    ma_sound_group buses[BusCount]{};
    unsigned busCount = 0;
    float busLevels[BusCount]{1, 1, 1, 1};
    ma_uint64 busSettled[BusCount]{};
    bool ready = false;
    std::atomic<std::uint64_t> memory{}, streams{};
    std::map<fs::path, Bank> banks;
    std::map<AudioPlayId, Playing> voices;
    std::map<AudioObjectId, Object> objects;
    Detail::Parameters globals;
    std::map<std::string, std::string> states;
    AudioTransform listener;
    PlaybackStats counters{};
    std::string error, bankError;
    fs::path pending;
    std::future<Bank> loading;
    BankStatus status = BankStatus::Idle;
    std::atomic<bool> cancel{};

    ma_uint64 Now() { return ma_engine_get_time_in_pcm_frames(&engine); }

    std::unique_ptr<Node> Stream(const fs::path& path, Bus bus, bool spatial)
    {
        auto n = std::make_unique<Node>();
        n->stream = std::make_unique<Reservation>(streams, 1, limits.maxStreams);
        const ma_uint32 flags = spatial ? 0 : MA_SOUND_FLAG_NO_SPATIALIZATION;
        if (offline)
        {
            // Offline rendering can run faster than a streaming worker.
            n->decoder = std::make_unique<Decoder>(path);
            Check(ma_sound_init_from_data_source(&engine, &n->decoder->value, flags,
                                                  &buses[bus], &n->sound), PathToUtf8(path));
        }
        else
        {
#ifdef _WIN32
            Check(ma_sound_init_from_file_w(&engine, path.c_str(), flags | MA_SOUND_FLAG_STREAM,
                                              &buses[bus], nullptr, &n->sound), PathToUtf8(path));
#else
            Check(ma_sound_init_from_file(&engine, path.c_str(), flags | MA_SOUND_FLAG_STREAM,
                                            &buses[bus], nullptr, &n->sound), PathToUtf8(path));
#endif
        }
        n->initialized = true;
        return n;
    }

    std::shared_ptr<Samples> Decode(const fs::path& path)
    {
        Decoder decoder(path);
        auto& d = decoder.value;
        ma_uint64 frames{};
        Check(ma_decoder_get_length_in_pcm_frames(&d, &frames), PathToUtf8(path));
        if (!frames || !d.outputChannels || frames > SIZE_MAX / sizeof(float) / d.outputChannels)
            throw std::runtime_error("Invalid clip length: " + PathToUtf8(path));
        auto pcm = std::make_shared<Samples>(memory, limits.residentBytes, frames, d.outputChannels);
        ma_uint64 offset = 0;
        while (offset < frames && !cancel)
        {
            ma_uint64 read{};
            const auto result = ma_decoder_read_pcm_frames(&d, pcm->data.data() + offset * d.outputChannels,
                std::min<ma_uint64>(frames - offset, 16384), &read);
            if (result != MA_AT_END) Check(result, PathToUtf8(path));
            offset += read;
            if (!read || result == MA_AT_END) break;
        }
        if (!offset || cancel) throw std::runtime_error("Empty or cancelled clip");
        pcm->data.resize(size_t(offset * d.outputChannels));
        return pcm;
    }

    // A worker builds an isolated candidate. Only atomics and the stable
    // miniaudio engine/groups are shared until the control thread publishes it.
    Bank Prepare(const fs::path& path, bool async = false)
    {
        std::ifstream input(path);
        const auto json = Json::parse(input);
        const bool modern = json.at("version") == 2;
        if ((!modern && json.at("version") != 1) || !json.at("events").is_object() || json.at("events").empty())
            throw std::runtime_error("Expected a version 1 or 2 bank with named events");
        Bank bank;
        std::map<fs::path, std::shared_ptr<Samples>> decoded;
        for (const auto& [name, j] : json.at("events").items())
        {
            if (name.empty()) throw std::runtime_error("Empty event name");
            auto& cue = bank[name];
            cue.bus = ParseBus(j.value("bus", std::string("effects")));
            cue.gain = j.value("gain", 1.f);
            const int priority = j.value("priority", 1);
            if (!std::isfinite(cue.gain) || cue.gain < 0 || priority < 0 || priority > 3)
                throw std::runtime_error("Invalid gain or priority");
            cue.priority = static_cast<unsigned>(priority);
            cue.loop = j.value("loop", false);
            cue.spatial = j.value("spatial", false);
            const bool stream = j.value("stream", false);
            cue.virtualize = !stream && cue.loop && cue.bus == Effects && j.value("virtualize", true);
            for (const auto& file : j.at("clips").get<std::vector<std::string>>())
            {
                if (cancel) throw std::runtime_error("Bank cancelled");
                Clip clip;
                clip.file = ResolveClip(path.parent_path(), file);
                if (!stream)
                {
                    auto& shared = decoded[clip.file];
                    if (!shared) shared = Decode(clip.file);
                    clip.samples = shared;
                }
                else if (j.value("prime", async && cue.bus == Music && streams.load() < limits.maxStreams))
                    clip.primed = Stream(clip.file, cue.bus, cue.spatial);
                else { Decoder validate(clip.file); }
                cue.clips.push_back(std::move(clip));
            }
            if (cue.clips.empty()) throw std::runtime_error("Event has no clips");
            cue.selector = j.value("selector", std::string{});
            if (modern)
            {
                if (cue.gain > 64.f) throw std::runtime_error("Excessive source gain: " + name);
                cue.variation = std::make_unique<Detail::Variation>();
                try { cue.variation->Load(j, name, cue.clips.size(), !cue.selector.empty(), limits.variationSeed); }
                catch (const std::exception& e) { throw std::runtime_error(name + ": " + e.what()); }
            }
            else if (j.contains("choices"))
            {
                cue.choices = j.at("choices").get<decltype(cue.choices)>();
                if (cue.selector.empty()) throw std::runtime_error("choices requires selector");
                for (const auto& choice : cue.choices)
                    if (choice.second >= cue.clips.size()) throw std::runtime_error("Invalid clip index");
            }
        }
        return bank;
    }

    void Publish(Bank bank)
    {
        for (const auto& [path, entries] : banks)
            if (path != pending)
                for (const auto& item : bank)
                    if (entries.contains(item.first)) throw std::runtime_error("Duplicate event: " + item.first);
        banks.insert_or_assign(pending, std::move(bank));
        status = BankStatus::Ready;
        error.clear();
    }

    void Poll()
    {
        if (!loading.valid() || loading.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        try
        {
            auto bank = loading.get();
            if (!cancel) Publish(std::move(bank));
        }
        catch (const std::exception& e)
        {
            if (!cancel) { bankError = error = e.what(); status = BankStatus::Failed; }
        }
        if (cancel) status = BankStatus::Cancelled;
    }

    void Close()
    {
        cancel = true;
        if (loading.valid()) { loading.wait(); loading = {}; }
        voices.clear();
        banks.clear();
        objects.clear();
        globals.clear();
        states.clear();
        while (busCount) ma_sound_group_uninit(&buses[--busCount]);
        if (ready) ma_engine_uninit(&engine);
        ready = false;
        status = BankStatus::Idle;
    }

    // A virtual loop has no decoder. Integrate its previous rate before a
    // parameter change so the new pitch never applies to elapsed time.
    static void Advance(Playing& v, ma_uint64 now)
    {
        const double position = std::fmod(double(v.cursor) + v.fraction +
            double(now - v.since) * v.info.pitch, double(v.samples->Frames()));
        v.cursor = static_cast<ma_uint64>(position);
        v.fraction = position - double(v.cursor);
        v.since = now;
    }

    void Modulate(Playing& v)
    {
        const auto obj = objects.find(v.owner);
        v.modulation.Apply(v.info, v.baseGain, globals,
            v.placement || obj == objects.end() ? nullptr : &obj->second.parameters);
        if (v.placement) v.info.gain *= v.placement->gain;
        v.info.pitch *= v.rate;
        if (v.node)
        {
            ma_sound_set_volume(&v.node->sound, v.info.gain);
            ma_sound_set_pitch(&v.node->sound, v.info.pitch);
        }
    }

    void Refresh(AudioObjectId owner, std::string_view key)
    {
        const auto now = Now();
        for (auto& [_, v] : voices)
        {
            if (owner != AudioObjectId::kInvalid && owner != v.owner) continue;
            const auto& curves = v.modulation.curves;
            if (!curves || std::none_of(curves->begin(), curves->end(),
                [&](const auto& c) { return c.name == key; })) continue;
            if (v.state == PlaybackState::Virtual) Advance(v, now);
            Modulate(v);
        }
    }

    // Within this distance a voice with a range is at its loudest.
    static float Near(const Playing& v) { return std::min(1.f, v.range * 0.5f); }

    // A fade to silence still runs out before its loop may go virtual.
    bool Settled(const Playing& v, ma_uint64 now) const { return now >= v.settled && now >= busSettled[v.bus]; }

    float Audibility(const Playing& v) const
    {
        float gain = v.info.gain * v.level * busLevels[v.bus] * ma_sound_group_get_volume(&buses[v.bus]);
        if (v.spatial)
        {
            const auto it = objects.find(v.owner);
            const auto p = v.placement ? v.placement->position :
                (it == objects.end() ? AudioTransform{}.position : it->second.transform.position);
            const float distance = p.DistanceTo(listener.position);
            if (v.range > 0) gain *= std::clamp((v.range - distance) / std::max(v.range - Near(v), 1e-3f), 0.f, 1.f);
            else gain /= std::max(1.f, distance);
        }
        return gain;
    }

    float Score(const Playing& v) const
    {
        const float gain = Audibility(v);
        return float(v.priority) * 2.f + gain / (1.f + gain);
    }

    unsigned Physical() const
    {
        return static_cast<unsigned>(std::count_if(voices.begin(), voices.end(),
            [](const auto& v) { return bool(v.second.node); }));
    }

    using Iterator = std::map<AudioPlayId, Playing>::iterator;
    Iterator Victim(const Playing& incoming)
    {
        // The first music, dialogue and UI slots are reclaimable by their
        // owners. Additional layers compete on normal priority.
        unsigned counts[BusCount]{};
        for (auto& [_, v] : voices) if (v.node) ++counts[v.bus];
        const bool reclaim = incoming.bus != Effects && !counts[incoming.bus];
        float lowest = reclaim ? 10.f : Score(incoming);
        auto victim = voices.end();
        for (auto it = voices.begin(); it != voices.end(); ++it)
        {
            auto& v = it->second;
            if (!v.node || (v.bus != Effects && counts[v.bus] == 1)) continue;
            if (v.state == PlaybackState::Paused || v.state == PlaybackState::Scheduled) continue;
            const float score = Score(v);
            if (score < lowest) { lowest = score; victim = it; }
        }
        return victim;
    }

    void BuildNode(Playing& v)
    {
        auto n = std::make_unique<Node>();
        auto& pcm = *v.samples;
        Check(ma_audio_buffer_ref_init(ma_format_f32, pcm.channels, pcm.data.data(), pcm.Frames(),
                                       &n->buffer), "PCM view");
        n->buffered = true;
        n->buffer.sampleRate = 48000;
        const ma_uint32 flags = v.spatial ? 0 : MA_SOUND_FLAG_NO_SPATIALIZATION;
        Check(ma_sound_init_from_data_source(&engine, &n->buffer, flags, &buses[v.bus], &n->sound), "Create voice");
        n->initialized = true;
        v.node = std::move(n);
    }

    void Start(Playing& v, ma_uint64 now)
    {
        auto* sound = &v.node->sound;
        ma_sound_set_volume(sound, v.info.gain);
        ma_sound_set_pitch(sound, v.info.pitch);
        ma_sound_set_looping(sound, v.loop);
        if (v.range > 0)
        {
            ma_sound_set_attenuation_model(sound, ma_attenuation_model_linear);
            ma_sound_set_min_distance(sound, Near(v));
            ma_sound_set_max_distance(sound, v.range);
        }
        if (v.fadeIn || v.level != 1)
            ma_sound_set_fade_in_pcm_frames(sound, v.fadeIn ? 0 : v.level, v.level, v.fadeIn);
        if (v.placement)
        {
            const auto& p = v.placement->position;
            ma_sound_set_position(sound, p.x, p.y, p.z);
            if (v.state != PlaybackState::Virtual)
            {
                Check(ma_sound_seek_to_pcm_frame(sound, v.cursor), "Set loop phase");
                ma_sound_set_fade_in_pcm_frames(sound, 0, 1, 576);
            }
        }
        else if (auto it = objects.find(v.owner); it != objects.end())
        {
            const auto& p = it->second.transform.position;
            ma_sound_set_position(sound, p.x, p.y, p.z);
        }
        if (v.state == PlaybackState::Virtual)
        {
            Advance(v, now);
            Check(ma_sound_seek_to_pcm_frame(sound, v.cursor), "Restore virtual cursor");
            ma_sound_set_fade_in_pcm_frames(sound, 0, v.level,
                std::max<ma_uint64>(240, v.settled > now ? v.settled - now : 0));
            ++counters.promotions;
        }
        ma_sound_set_start_time_in_pcm_frames(sound, v.start);
        Check(ma_sound_start(sound), "Start voice");
        v.state = v.start > now ? PlaybackState::Scheduled : PlaybackState::Playing;
    }

    void Evict(Iterator it, ma_uint64 now, bool stolen = true)
    {
        auto& v = it->second;
        if (stolen) ++counters.stolen;
        if (v.virtualize && v.state == PlaybackState::Playing && voices.size() <= limits.logicalVoices)
        {
            ma_sound_stop(&v.node->sound);
            ma_sound_get_cursor_in_pcm_frames(&v.node->sound, &v.cursor);
            v.fraction = 0;
            v.since = now;
            v.node.reset();
            v.state = PlaybackState::Virtual;
        }
        else voices.erase(it);
    }

    PlaybackState Current(const Playing& v, ma_uint64 now) const
    {
        if (v.state == PlaybackState::Paused || v.state == PlaybackState::Virtual) return v.state;
        if (v.state == PlaybackState::FadingOut && now >= v.end) return PlaybackState::Finished;
        if (ma_sound_at_end(&v.node->sound)) return PlaybackState::Finished;
        if (v.state == PlaybackState::Scheduled && now >= v.start) return PlaybackState::Playing;
        return v.state;
    }

    void Collect()
    {
        Poll();
        const auto now = Now();
        for (auto it = voices.begin(); it != voices.end();)
        {
            auto& v = it->second;
            v.state = Current(v, now);
            if (v.state == PlaybackState::Finished) it = voices.erase(it);
            else ++it;
        }
    }

    // Called at control ticks and between offline blocks, never in the device callback.
    void Balance()
    {
        Collect();
        const auto now = Now();
        // Hysteresis keeps low-level loops from toggling at the boundary.
        for (auto it = voices.begin(); it != voices.end();)
        {
            auto current = it++;
            const auto& v = current->second;
            if (v.virtualize && v.state == PlaybackState::Playing && Settled(v, now) && Audibility(v) < 0.001f)
                Evict(current, now, false);
        }
        for (;;)
        {
            auto best = voices.end();
            float high = 0;
            for (auto it = voices.begin(); it != voices.end(); ++it)
            {
                if (it->second.state != PlaybackState::Virtual || Audibility(it->second) < 0.002f) continue;
                const float score = Score(it->second);
                if (best == voices.end() || score > high) { high = score; best = it; }
            }
            if (best == voices.end()) return;
            auto victim = voices.end();
            if (Physical() >= limits.physicalVoices)
            {
                victim = Victim(best->second);
                if (victim == voices.end() || high <= Score(victim->second) + 0.005f) return;
            }
            try
            {
                BuildNode(best->second);
                Start(best->second, now);
                if (victim != voices.end()) Evict(victim, now);
            }
            catch (const std::exception& e) { error = e.what(); voices.erase(best); }
        }
    }
};

MiniaudioPlayback::MiniaudioPlayback(bool offline, PlaybackConfig config)
    : m(std::make_unique<Impl>(offline, config)) {}
MiniaudioPlayback::~MiniaudioPlayback() { Shutdown(); }

bool MiniaudioPlayback::Initialize()
{
    std::lock_guard lock(m->mutex);
    if (m->ready) return true;
    const auto& limits = m->limits;
    if (!limits.physicalVoices || limits.logicalVoices < limits.physicalVoices ||
        !(limits.limiterCeiling > 0 && limits.limiterCeiling <= 1))
    { m->error = "Invalid audio limits"; return false; }
    m->output.Reset(limits.limiterCeiling);
    m->counters = {};
    auto config = ma_engine_config_init();
    config.noDevice = m->offline;
    config.channels = 2;
    config.sampleRate = 48000;
    config.onProcess = MasterOutput::Process;
    config.pProcessUserData = &m->output;
    try
    {
        Check(ma_engine_init(&config, &m->engine), "Initialize stereo output");
        m->ready = true;
        for (; m->busCount < BusCount; ++m->busCount)
            Check(ma_sound_group_init(&m->engine, MA_SOUND_FLAG_NO_SPATIALIZATION,
                    nullptr, &m->buses[m->busCount]), "Create mix bus");
        std::fill(std::begin(m->busLevels), std::end(m->busLevels), 1.f);
        std::fill(std::begin(m->busSettled), std::end(m->busSettled), 0);
        m->error.clear();
        return true;
    }
    catch (const std::exception& e) { m->error = e.what(); m->Close(); return false; }
}
void MiniaudioPlayback::Shutdown() { std::lock_guard lock(m->mutex); m->Close(); }
void MiniaudioPlayback::RenderAudio()
{
    std::lock_guard lock(m->mutex);
    if (m->ready) m->Balance();
}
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

bool MiniaudioPlayback::LoadBankAsync(const char* filename)
{
    std::lock_guard lock(m->mutex);
    if (!m->ready || !filename) return false;
    m->Poll();
    if (m->loading.valid()) { m->error = "Bank load in progress"; return false; }
    try
    {
        m->cancel = false;
        m->pending = fs::weakly_canonical(fs::absolute(PathFromUtf8(filename)));
        m->loading = std::async(std::launch::async, [impl = m.get(), path = m->pending] {
            return impl->Prepare(path, true);
        });
        m->status = BankStatus::Loading;
        m->error.clear();
        return true;
    }
    catch (const std::exception& e) { m->bankError = m->error = e.what(); m->status = BankStatus::Failed; return false; }
}

BankStatus MiniaudioPlayback::PollBank()
{
    std::lock_guard lock(m->mutex);
    m->Poll();
    if (m->status == BankStatus::Failed) m->error = m->bankError;
    return m->status;
}

bool MiniaudioPlayback::LoadBank(const char* filename)
{
    std::lock_guard lock(m->mutex);
    if (!m->ready || !filename) return false;
    m->Poll();
    if (m->loading.valid()) { m->error = "Bank load in progress"; return false; }
    try
    {
        m->cancel = false;
        m->pending = fs::canonical(PathFromUtf8(filename));
        m->Publish(m->Prepare(m->pending));
        return true;
    }
    catch (const std::exception& e) { m->bankError = m->error = e.what(); m->status = BankStatus::Failed; return false; }
}

void MiniaudioPlayback::UnloadBank(const char* filename)
{
    std::lock_guard lock(m->mutex);
    if (!filename || !m->ready) return;
    std::error_code ec;
    const auto absolute = fs::absolute(PathFromUtf8(filename), ec);
    if (ec) return;
    auto path = fs::weakly_canonical(absolute, ec);
    if (ec) return;
    if (path == m->pending)
    {
        if (m->loading.valid()) m->cancel = true;
        else m->status = BankStatus::Idle;
    }
    std::erase_if(m->voices, [&](const auto& v) { return v.second.bank == path; });
    m->banks.erase(path);
}

AudioPlayId MiniaudioPlayback::PostEvent(const char* name, AudioObjectId owner)
{
    return Submit(name, owner, 0, -1);
}
AudioPlayId MiniaudioPlayback::PlayAt(const char* name, std::uint64_t frame, AudioObjectId owner)
{
    return Submit(name, owner, frame, -1);
}
AudioPlayId MiniaudioPlayback::Submit(const char* name, AudioObjectId owner, std::uint64_t frame, int priority,
                                      const Placement* placement, const PlaybackOptions* options)
{
    std::lock_guard lock(m->mutex);
    if (!m->ready || !name) return AudioPlayId::kInvalid;
    m->Collect();
    for (auto& [path, bank] : m->banks)
    {
        auto found = bank.find(name);
        if (found == bank.end()) continue;
        auto& cue = found->second;
        Playing v;
        if (placement)
        {
            if (!cue.spatial || !cue.virtualize)
            {
                ++m->counters.rejected;
                m->error = std::string(name) + ": expected a virtualizable spatial effects loop";
                return AudioPlayId::kInvalid;
            }
            v.placement = *placement;
        }
        v.owner = owner;
        v.bank = path;
        v.priority = priority < 0 ? cue.priority : std::max(cue.priority, unsigned(priority));
        v.baseGain = cue.gain;
        v.bus = cue.bus;
        v.loop = cue.loop;
        v.spatial = cue.spatial;
        v.virtualize = cue.virtualize;
        v.start = frame;
        if (options)
        {
            if (!std::isfinite(options->gain) || options->gain < 0 || options->gain > 64 ||
                !(options->pitch > 0 && options->pitch <= 16) || !std::isfinite(options->range))
            {
                ++m->counters.rejected;
                m->error = std::string(name) + ": invalid gain, pitch or range";
                return AudioPlayId::kInvalid;
            }
            v.level = options->gain;
            v.rate = options->pitch;
            v.fadeIn = ma_uint64(options->fadeInMs) * 48;
            v.settled = m->Now() + v.fadeIn;
            if (options->bus) v.bus = static_cast<Bus>(*options->bus);
            if (options->loop) v.loop = *options->loop;
            if (options->range > 0) { v.spatial = true; v.range = options->range; }
            // The rule the bank itself follows: only effects that go round and round.
            v.virtualize = cue.virtualize && v.loop && v.bus == Effects;
        }
        auto object = m->objects.find(owner);
        auto index = cue.next;
        const std::string* value = nullptr;
        if (!cue.selector.empty())
        {
            if (auto state = m->states.find(cue.selector); state != m->states.end()) value = &state->second;
            if (!placement && object != m->objects.end())
            {
                auto sw = object->second.switches.find(cue.selector);
                if (sw != object->second.switches.end()) value = &sw->second;
            }
            if (value && cue.choices.contains(*value)) index = cue.choices.at(*value);
        }
        Detail::Variation::Selection selected;
        if (cue.variation)
        {
            if (!cue.variation->Select(owner, value, selected))
            {
                ++m->counters.rejected;
                m->error = std::string(name) + ": no matching " + cue.selector + " or Default pool";
                return AudioPlayId::kInvalid;
            }
            index = selected.index;
            v.modulation = selected.modulation;
        }
        v.info.clipIndex = static_cast<std::uint32_t>(index);
        m->Modulate(v);

        const auto now = m->Now();
        const bool logicalFull = m->voices.size() >= m->limits.logicalVoices;
        const bool full = m->Physical() >= m->limits.physicalVoices;
        auto victim = full || logicalFull ? m->Victim(v) : m->voices.end();
        if ((full || logicalFull) && victim == m->voices.end())
        {
            if (logicalFull || !v.virtualize || frame > now)
            {
                ++m->counters.rejected;
                m->error = "Voice budget exhausted";
                return AudioPlayId::kInvalid;
            }
            v.state = PlaybackState::Virtual;
            v.since = now;
        }
        auto& clip = cue.clips[index];
        v.samples = clip.samples;
        if (placement) v.cursor = placement->phase % v.samples->Frames();
        const auto id = NextId();
        if (id == AudioPlayId::kInvalid) { m->error = "Play ID exhausted"; return id; }
        try
        {
            if (v.state != PlaybackState::Virtual)
            {
                if (v.samples) m->BuildNode(v);
                else v.node = clip.primed && v.bus == cue.bus && v.spatial == cue.spatial
                    ? std::move(clip.primed) : m->Stream(clip.file, v.bus, v.spatial);
                m->Start(v, now);
            }
            m->voices.emplace(id, std::move(v));
            if (victim != m->voices.end()) m->Evict(victim, now);
        }
        catch (const std::exception& e)
        {
            ++m->counters.rejected;
            m->error = e.what();
            return AudioPlayId::kInvalid;
        }
        if (cue.variation) cue.variation->Commit(owner, selected);
        else cue.next = (index + 1) % cue.clips.size();
        m->error.clear();
        return id;
    }
    ++m->counters.rejected;
    m->error = std::string("Unknown audio event: ") + name;
    return AudioPlayId::kInvalid;
}

AudioPlayId MiniaudioPlayback::PlayVoice(std::span<const float> samples, AudioObjectId owner,
                                          float pitch, float range)
{
    std::lock_guard lock(m->mutex);
    if (!m->ready || samples.empty() || !(pitch > 0 && pitch <= 16) || !std::isfinite(range) ||
        range < 0 || (range > 0 && !m->objects.contains(owner))) return AudioPlayId::kInvalid;
    m->Collect();
    if (m->voices.size() >= m->limits.logicalVoices || m->Physical() >= m->limits.physicalVoices ||
        samples.size() > m->limits.residentBytes / sizeof(float))
    {
        ++m->counters.rejected;
        return AudioPlayId::kInvalid;
    }
    const auto id = NextId();
    if (id == AudioPlayId::kInvalid) return id;
    try
    {
        Playing v;
        v.bus = Voice;
        v.baseGain = 1;
        v.rate = pitch;
        v.owner = owner;
        v.range = range;
        v.spatial = range > 0;
        v.samples = std::make_shared<Samples>(m->memory, m->limits.residentBytes, samples.size(), 1);
        std::copy(samples.begin(), samples.end(), v.samples->data.begin());
        m->Modulate(v);
        m->BuildNode(v);
        m->Start(v, m->Now());
        m->voices.emplace(id, std::move(v));
        return id;
    }
    catch (const std::exception& error)
    {
        ++m->counters.rejected;
        m->error = error.what();
        return AudioPlayId::kInvalid;
    }
}

void MiniaudioPlayback::StopEvent(AudioPlayId id)
{
    std::lock_guard lock(m->mutex);
    m->voices.erase(id);
}
void MiniaudioPlayback::StopAll(AudioObjectId id)
{
    std::lock_guard lock(m->mutex);
    std::erase_if(m->voices, [&](const auto& v) { return v.second.owner == id; });
}
std::uint64_t MiniaudioPlayback::ClockFrames() const
{
    std::lock_guard lock(m->mutex);
    return m->ready ? m->Now() : 0;
}
PlaybackState MiniaudioPlayback::State(AudioPlayId id) const
{
    std::lock_guard lock(m->mutex);
    const auto it = m->voices.find(id);
    return it == m->voices.end() ? PlaybackState::Finished : m->Current(it->second, m->Now());
}
PlaybackStats MiniaudioPlayback::Stats() const
{
    std::lock_guard lock(m->mutex);
    auto s = m->counters;
    s.residentBytes = m->memory.load();
    s.streams = static_cast<unsigned>(m->streams.load());
    m->output.Snapshot(s);
    for (const auto& [_, v] : m->voices)
    {
        const auto state = m->Current(v, m->Now());
        if (state == PlaybackState::Finished) continue;
        if (v.node) ++s.physical;
        if (state == PlaybackState::Paused) ++s.paused;
        if (state == PlaybackState::Scheduled) ++s.scheduled;
        if (state == PlaybackState::Virtual) ++s.virtualized;
    }
    return s;
}
bool MiniaudioPlayback::IsPlaying(AudioPlayId id)
{
    const auto state = State(id);
    return state == PlaybackState::Playing || state == PlaybackState::FadingOut;
}
bool MiniaudioPlayback::Pause(AudioPlayId id)
{
    std::lock_guard lock(m->mutex);
    auto it = m->voices.find(id);
    if (it == m->voices.end()) return false;
    auto& v = it->second;
    const auto now = m->Now();
    const auto state = m->Current(v, now);
    // Paused with everything else: from now on it waits for its own Resume.
    if (state == PlaybackState::Paused) return std::exchange(v.heldByAll, false);
    if (state == PlaybackState::Virtual)
        Impl::Advance(v, now);
    else if (state != PlaybackState::Playing || ma_sound_stop(&v.node->sound) != MA_SUCCESS) return false;
    v.state = PlaybackState::Paused;
    return true;
}
bool MiniaudioPlayback::Resume(AudioPlayId id)
{
    std::lock_guard lock(m->mutex);
    auto it = m->voices.find(id);
    if (it == m->voices.end() || it->second.state != PlaybackState::Paused) return false;
    auto& v = it->second;
    if (!v.node)
    {
        v.state = PlaybackState::Virtual;
        v.since = m->Now();
        return true;
    }
    if (ma_sound_start(&v.node->sound) != MA_SUCCESS) return false;
    v.state = PlaybackState::Playing;
    v.heldByAll = false;
    return true;
}
bool MiniaudioPlayback::MoveInstance(AudioPlayId id, Math::Vec3 position, float gain)
{
    std::lock_guard lock(m->mutex);
    auto it = m->voices.find(id);
    if (it == m->voices.end() || !it->second.placement) return false;
    auto& voice = it->second;
    auto& placement = *voice.placement;
    placement.position = position;
    if (voice.node) ma_sound_set_position(&voice.node->sound, position.x, position.y, position.z);
    if (placement.gain != gain)
    {
        placement.gain = gain;
        m->Modulate(voice);
    }
    return true;
}

bool MiniaudioPlayback::SetGain(AudioPlayId id, float gain, std::uint32_t ms)
{
    if (!(gain >= 0 && gain <= 64)) return false;
    std::lock_guard lock(m->mutex);
    auto it = m->voices.find(id);
    if (it == m->voices.end()) return false;
    auto& v = it->second;
    const auto now = m->Now();
    const auto state = m->Current(v, now);
    if (state == PlaybackState::Finished || state == PlaybackState::FadingOut) return false;
    v.level = gain;
    // Even a change at once takes a moment, so it is never heard as a click.
    const auto frames = std::max<ma_uint64>(ma_uint64(ms) * 48, 240);
    v.settled = now + frames;
    if (v.node) ma_sound_set_fade_in_pcm_frames(&v.node->sound, -1, gain, frames);
    return true;
}
bool MiniaudioPlayback::SetPitch(AudioPlayId id, float pitch)
{
    if (!(pitch > 0 && pitch <= 16)) return false;
    std::lock_guard lock(m->mutex);
    auto it = m->voices.find(id);
    if (it == m->voices.end()) return false;
    auto& v = it->second;
    const auto now = m->Now();
    if (m->Current(v, now) == PlaybackState::Finished) return false;
    if (v.state == PlaybackState::Virtual) Impl::Advance(v, now);
    v.rate = pitch;
    m->Modulate(v);
    return true;
}
bool MiniaudioPlayback::FadeBus(AudioBus bus, float gain, std::uint32_t ms)
{
    const auto index = static_cast<unsigned>(bus);
    if (index >= BusCount || !(gain >= 0 && gain <= 64)) return false;
    std::lock_guard lock(m->mutex);
    if (!m->ready) return false;
    const auto frames = std::max<ma_uint64>(ma_uint64(ms) * 48, 240);
    m->busLevels[index] = gain;
    m->busSettled[index] = m->Now() + frames;
    ma_sound_group_set_fade_in_pcm_frames(&m->buses[index], -1, gain, frames);
    return true;
}
void MiniaudioPlayback::PauseAll()
{
    std::lock_guard lock(m->mutex);
    if (!m->ready) return;
    const auto now = m->Now();
    for (auto& [_, v] : m->voices)
    {
        if (v.bus == UI) continue;
        const auto state = m->Current(v, now);
        if (state == PlaybackState::Virtual) Impl::Advance(v, now);
        else if (state != PlaybackState::Playing || ma_sound_stop(&v.node->sound) != MA_SUCCESS) continue;
        v.state = PlaybackState::Paused;
        v.heldByAll = true;
    }
}
void MiniaudioPlayback::ResumeAll()
{
    std::lock_guard lock(m->mutex);
    if (!m->ready) return;
    for (auto& [_, v] : m->voices)
    {
        if (!std::exchange(v.heldByAll, false) || v.state != PlaybackState::Paused) continue;
        if (!v.node) { v.state = PlaybackState::Virtual; v.since = m->Now(); }
        else if (ma_sound_start(&v.node->sound) == MA_SUCCESS) v.state = PlaybackState::Playing;
    }
}

bool MiniaudioPlayback::FadeOut(AudioPlayId id, std::uint32_t ms)
{
    std::lock_guard lock(m->mutex);
    auto it = m->voices.find(id);
    if (it == m->voices.end()) return false;
    auto& v = it->second;
    const auto now = m->Now();
    if (!ms || m->Current(v, now) != PlaybackState::Playing) { m->voices.erase(it); return true; }
    if (ma_sound_stop_with_fade_in_milliseconds(&v.node->sound, ms) != MA_SUCCESS) return false;
    v.state = PlaybackState::FadingOut;
    v.end = now + ma_uint64(ms) * 48;
    return true;
}
bool MiniaudioPlayback::RenderOffline(std::span<float> stereo)
{
    std::lock_guard lock(m->mutex);
    if (!m->ready || !m->offline || stereo.size() % 2) return false;
    if (stereo.empty()) return true;
    m->Balance();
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
    std::lock_guard lock(m->mutex);
    m->objects.erase(id);
    for (auto& bank : m->banks)
        for (auto& [_, cue] : bank.second)
            if (cue.variation) cue.variation->Forget(id);
}
void MiniaudioPlayback::SetObjectTransform(AudioObjectId id, const AudioTransform& t)
{
    std::lock_guard lock(m->mutex);
    m->objects[id].transform = t;
    for (auto& [_, v] : m->voices)
        if (!v.placement && v.owner == id && v.node) ma_sound_set_position(&v.node->sound, t.position.x, t.position.y, t.position.z);
}
void MiniaudioPlayback::SetListenerTransform(const AudioTransform& t)
{
    std::lock_guard lock(m->mutex);
    if (!m->ready) return;
    m->listener = t;
    ma_engine_listener_set_position(&m->engine, 0, t.position.x, t.position.y, t.position.z);
    ma_engine_listener_set_direction(&m->engine, 0, t.forward.x, t.forward.y, t.forward.z);
    ma_engine_listener_set_world_up(&m->engine, 0, t.up.x, t.up.y, t.up.z);
}
bool MiniaudioPlayback::GetVoiceInfo(AudioPlayId id, VoiceInfo& info) const
{
    std::lock_guard lock(m->mutex);
    const auto it = m->voices.find(id);
    if (it == m->voices.end() || m->Current(it->second, m->Now()) == PlaybackState::Finished) return false;
    info = it->second.info;
    return true;
}
void MiniaudioPlayback::ClearObjectRTPC(AudioObjectId owner, const char* key)
{
    std::lock_guard lock(m->mutex);
    const auto it = m->objects.find(owner);
    if (m->ready && key && it != m->objects.end() && it->second.parameters.erase(key))
        m->Refresh(owner, key);
}
void MiniaudioPlayback::SetRTPC(AudioObjectId obj, const char* key, float value)
{
    if (!key || !*key || !std::isfinite(value)) return;
    std::lock_guard lock(m->mutex);
    if (!m->ready) return;
    const std::string_view name(key);
    if (obj != AudioObjectId::kInvalid)
    {
        auto& local = m->objects[obj].parameters;
        if (auto it = local.find(key); it != local.end() && it->second == value) return;
        local[key] = value;
        m->Refresh(obj, key);
        return;
    }
    if (name == "MasterVolume" || name == "EffectsVolume" || name == "VoiceVolume" ||
        name == "MusicVolume" || name == "UIVolume")
    {
        if (value < 0) return;
    }
    else
    {
        m->globals[key] = value;
        m->Refresh(obj, key);
        return;
    }
    if (name == "MasterVolume") ma_engine_set_volume(&m->engine, value);
    else if (name == "EffectsVolume") ma_sound_group_set_volume(&m->buses[Effects], value);
    else if (name == "MusicVolume") ma_sound_group_set_volume(&m->buses[Music], value);
    else if (name == "UIVolume") ma_sound_group_set_volume(&m->buses[UI], value);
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
