// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Audio/AudioCrowd.h"
#include "SagaEngine/Audio/AudioEngine.h"
#include "SagaEngine/Math/GeometryBatch.h"
#include "SagaEngine/Math/SpatialGrid3.h"
#include "MiniaudioPlayback.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <mutex>
#include <utility>
#include <vector>

namespace SagaEngine::Audio
{
namespace
{
using Math::Vec3;
using Math::GridCell3;

struct VoiceKey
{
    CrowdTier tier;
    std::uint64_t id{};
    GridCell3 cell{};
    bool operator==(const VoiceKey&) const = default;

    // Independent, reproducible offsets even for consecutive IDs.
    std::uint64_t Phase() const
    {
        auto hash = id + 0x9e3779b97f4a7c15ULL + static_cast<unsigned>(tier);
        for (auto value : {cell.x, cell.y, cell.z})
        {
            hash ^= static_cast<std::uint64_t>(value);
            hash = (hash ^ (hash >> 30)) * 0xbf58476d1ce4e5b9ULL;
            hash = (hash ^ (hash >> 27)) * 0x94d049bb133111ebULL;
            hash ^= hash >> 31;
        }
        return hash;
    }
};

struct Point
{
    CrowdSource source;
    float distanceSquared{};
    unsigned band{};
    bool taken{};
};

struct Target
{
    VoiceKey key;
    Vec3 position;
    float gain;
    std::size_t count;
    AudioPlayId play{};
};

struct Bin
{
    GridCell3 cell;
    std::size_t index;
};

struct Candidate
{
    Target target;
    double score, energy;
    std::size_t first;
};

bool ValidConfig(const CrowdConfig& c)
{
    const double outer = double(c.audibleRadius) + c.hysteresis;
    return c.hysteresis >= 0 && c.individualRadius > c.hysteresis &&
        c.groupRadius > c.individualRadius + 2 * c.hysteresis &&
        c.audibleRadius > c.groupRadius + 2 * c.hysteresis &&
        outer * outer <= std::numeric_limits<float>::max() && c.groupCell > 0 &&
        c.ambienceCell >= c.groupCell && std::isfinite(c.ambienceCell) &&
        (!c.individuals || !c.individualEvent.empty()) &&
        (!c.groups || !c.groupEvent.empty()) &&
        (!c.ambience || !c.ambienceEvent.empty()) &&
        std::uint64_t(c.individuals) + c.groups + c.ambience <= kMaxConcurrentVoices;
}
} // namespace

struct AudioCrowd::Impl
{
    AudioEngine& engine;
    const CrowdConfig config;
    CrowdStats stats;
    std::vector<Point> points, previous;
    std::vector<float> x, y, z, distances;
    std::vector<Bin> bins;
    std::vector<Candidate> candidates;
    std::vector<Target> targets, active;
    std::vector<AudioPlayId> releasing;
    std::vector<CrowdVoice> voices;

    Impl(AudioEngine& audio, CrowdConfig settings) : engine(audio), config(std::move(settings)) {}

    bool Classify(std::span<const CrowdSource> sources, Vec3 listener)
    {
        points.clear();
        for (const auto& s : sources)
        {
            if (s.position.IsFinite() && s.activity > 0 && s.activity <= 1 &&
                s.activity * s.activity > 0) points.push_back({s});
        }
        // Stable order gives identical reductions after a change in enumeration.
        const auto byId = [](const Point& a, const Point& b) { return a.source.id < b.source.id; };
        if (!std::is_sorted(points.begin(), points.end(), byId))
            std::sort(points.begin(), points.end(), byId);
        const auto n = points.size();
        x.resize(n); y.resize(n); z.resize(n); distances.resize(n);
        for (std::size_t i = 0; i < n; ++i)
        {
            if (i && points[i - 1].source.id == points[i].source.id) return false;
            const auto p = points[i].source.position;
            x[i] = p.x; y[i] = p.y; z[i] = p.z;
        }
        if (!Math::DistanceSquaredBatch({listener, listener}, {x, y, z}, distances)) return false;

        stats = {};
        stats.inactive = sources.size() - n;
        auto last = previous.begin();
        for (std::size_t i = 0; i < n; ++i)
        {
            auto& point = points[i];
            point.distanceSquared = distances[i];
            while (last != previous.end() && byId(*last, point)) ++last;
            const bool known = last != previous.end() && last->source.id == point.source.id;
            for (float radius : {config.individualRadius, config.groupRadius, config.audibleRadius})
            {
                if (known) radius += last->band <= point.band ? config.hysteresis : -config.hysteresis;
                if (point.distanceSquared <= double(radius) * radius) break;
                ++point.band;
            }
            if (point.band == 3) ++stats.outside;
        }
        return true;
    }

    // At the last tier, fold overflow into the nearest selected bed. Preserve
    // the dominant direction instead of averaging opposing cells onto the ear.
    void MergeAmbience(std::size_t count, Vec3 listener)
    {
        for (std::size_t i = count; i < candidates.size(); ++i)
        {
            const auto& extra = candidates[i];
            const auto p = extra.target.position;
            auto closest = std::min_element(candidates.begin(), candidates.begin() + count,
                [p](const Candidate& a, const Candidate& b) {
                    return p.DistanceSqTo(a.target.position) < p.DistanceSqTo(b.target.position);
                });
            closest->energy += extra.energy;
            closest->target.count += extra.target.count;
        }
        for (std::size_t i = 0; i < count; ++i)
        {
            auto& item = candidates[i];
            // Undo attenuation at the representative before the spatializer
            // applies it. A soft ceiling keeps dense crowds below 6x gain.
            const double distanceSq = std::clamp(double(listener.DistanceSqTo(item.target.position)),
                                                 1.0, double(std::numeric_limits<float>::max()));
            const double power = item.energy * distanceSq;
            item.target.gain = float(std::sqrt(power / (1.0 + power / 36.0)));
        }
    }

    void Select(CrowdTier tier, unsigned budget, float width, Vec3 listener)
    {
        if (!budget) return;
        const bool single = tier == CrowdTier::Individual;
        bins.clear();
        candidates.clear();
        for (std::size_t i = 0; i < points.size(); ++i)
        {
            const auto& p = points[i];
            if (p.taken || p.band > static_cast<unsigned>(tier)) continue;
            if (single) bins.push_back({{}, i});
            else if (auto cell = Math::CellAt(p.source.position, width)) bins.push_back({*cell, i});
        }
        if (!single)
            std::sort(bins.begin(), bins.end(), [](const Bin& a, const Bin& b) {
                return a.cell == b.cell ? a.index < b.index : a.cell < b.cell;
            });

        for (std::size_t i = 0; i < bins.size();)
        {
            const auto first = i;
            const auto cell = bins[i].cell;
            const VoiceKey key{tier, single ? points[bins[i].index].source.id : 0, cell};
            Math::WeightedCentroid3 centre;
            double score = 0;
            do
            {
                const auto& p = points[bins[i++].index];
                const float power = p.source.activity * p.source.activity;
                centre.Add(p.source.position, power);
                score += power / std::max(1.f, p.distanceSquared);
            } while (!single && i < bins.size() && bins[i].cell == cell);
            const double energy = score;
            if (std::any_of(active.begin(), active.end(), [&](const Target& t) { return t.key == key; }))
                score *= 1.25;
            const float gain = float(std::min(6.0, std::sqrt(centre.Weight())));
            candidates.push_back({{key, *centre.Centre(), gain, i - first}, score, energy, first});
        }

        const auto count = std::min<std::size_t>(budget, candidates.size());
        std::partial_sort(candidates.begin(), candidates.begin() + count, candidates.end(),
            [](const Candidate& a, const Candidate& b) {
                return a.score == b.score ? a.first < b.first : a.score > b.score;
            });
        if (tier == CrowdTier::Ambience && count) MergeAmbience(count, listener);
        for (std::size_t i = 0; i < count; ++i)
        {
            const auto& item = candidates[i];
            targets.push_back(item.target);
            if (tier == CrowdTier::Ambience) continue;
            // Only selected sources are consumed. Overflow can still enter a coarser tier.
            for (std::size_t k = 0; k < item.target.count; ++k)
                points[bins[item.first + k].index].taken = true;
        }
    }

    void Reconcile(MiniaudioPlayback& backend, float seconds)
    {
        const auto budget = config.individuals + config.groups + config.ambience;
        const float blend = -std::expm1(-seconds * 16.f);
        std::erase_if(releasing, [&](AudioPlayId id) { return engine.State(id) == PlaybackState::Finished; });
        std::size_t retained = 0;
        for (const auto& old : active)
        {
            auto next = std::find_if(targets.begin(), targets.end(),
                [&](const Target& t) { return t.key == old.key; });
            if (next == targets.end())
            {
                if (engine.FadeOut(old.play, 12) && engine.State(old.play) == PlaybackState::FadingOut)
                    releasing.push_back(old.play);
                else engine.Stop(old.play);
                continue;
            }
            if (next->key.tier != CrowdTier::Individual)
                next->position = old.position.Lerp(next->position, blend);
            next->gain = std::lerp(old.gain, next->gain, blend);
            if (backend.MoveInstance(old.play, next->position, next->gain))
            {
                next->play = old.play;
                ++retained;
            }
        }

        active.clear();
        voices.clear();
        stats.releasing = releasing.size();
        for (auto& t : targets)
        {
            if (t.play == AudioPlayId::kInvalid)
            {
                // Fading tails count against the same budget. Retry next control tick.
                if (retained + stats.started + releasing.size() >= budget) continue;
                const auto& event = t.key.tier == CrowdTier::Individual ? config.individualEvent :
                    (t.key.tier == CrowdTier::Group ? config.groupEvent : config.ambienceEvent);
                const MiniaudioPlayback::Placement placement{t.position, t.gain, t.key.Phase()};
                t.play = backend.Submit(event.c_str(), AudioObjectId::kInvalid, 0, -1, &placement);
                if (t.play == AudioPlayId::kInvalid) { ++stats.rejected; continue; }
                ++stats.started;
            }
            active.push_back(t);
        }
        // A later submission can displace an earlier virtualizable voice
        // when the engine-wide logical limit is lower than the crowd budget.
        std::erase_if(active, [&](const Target& t) { return engine.State(t.play) == PlaybackState::Finished; });
        for (const auto& t : active)
        {
            voices.push_back({t.key.tier, t.play, t.position, t.gain, t.count});
            stats.represented += t.count;
        }
        stats.omitted = points.size() - stats.outside - stats.represented;
    }
};

AudioCrowd::AudioCrowd(AudioEngine& engine, CrowdConfig config)
    : m(std::make_unique<Impl>(engine, std::move(config))) {}

AudioCrowd::~AudioCrowd() { Stop(); }

bool AudioCrowd::Update(std::span<const CrowdSource> sources, float seconds)
{
    auto& engine = m->engine;
    if (!engine.m_initialized || !engine.m_native || !ValidConfig(m->config) ||
        !std::isfinite(seconds) || seconds < 0) return false;
    Vec3 listener;
    {
        std::lock_guard lock(engine.m_shapeMutex);
        listener = engine.m_listenerCtx.listenerTransform.position;
    }
    if (!m->Classify(sources, listener)) return false;
    m->targets.clear();
    m->Select(CrowdTier::Individual, m->config.individuals, 0, listener);
    m->Select(CrowdTier::Group, m->config.groups, m->config.groupCell, listener);
    m->Select(CrowdTier::Ambience, m->config.ambience, m->config.ambienceCell, listener);
    m->Reconcile(*engine.m_native, seconds);
    m->previous.swap(m->points);
    return true;
}

void AudioCrowd::Stop()
{
    for (const auto& t : m->active) m->engine.Stop(t.play);
    for (const auto id : m->releasing) m->engine.Stop(id);
    m->active.clear();
    m->voices.clear();
    m->previous.clear();
    m->releasing.clear();
    m->stats = {};
}

CrowdStats AudioCrowd::Stats() const { return m->stats; }
std::span<const CrowdVoice> AudioCrowd::Voices() const { return m->voices; }
} // namespace SagaEngine::Audio
