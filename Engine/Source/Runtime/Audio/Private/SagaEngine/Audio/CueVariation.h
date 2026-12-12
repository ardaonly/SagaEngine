// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "SagaEngine/Audio/AudioTypes.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <memory>
#include <numeric>
#include <stdexcept>
#include <vector>

namespace SagaEngine::Audio::Detail
{
using Json = nlohmann::json;
using Parameters = std::map<std::string, float>;

struct Curve
{
    struct Point { float input, gainDb, semitones; };
    std::string name;
    float fallback{};
    std::vector<Point> points;

    Point Evaluate(float input) const
    {
        if (input <= points.front().input) return points.front();
        if (input >= points.back().input) return points.back();
        const auto it = std::upper_bound(points.begin(), points.end(), input,
            [](float x, const Point& point) { return x < point.input; });
        const auto& a = *(it - 1);
        const auto& b = *it;
        const float t = float((double(input) - a.input) / (double(b.input) - a.input));
        return {input, std::lerp(a.gainDb, b.gainDb, t), std::lerp(a.semitones, b.semitones, t)};
    }
};
using Curves = std::vector<Curve>;

struct Modulation
{
    std::shared_ptr<const Curves> curves;
    float gainDb{}, semitones{};

    void Apply(VoiceInfo& info, float gain, const Parameters& globals, const Parameters* local) const
    {
        float db = gainDb, pitch = semitones;
        if (curves)
        {
            for (const auto& curve : *curves)
            {
                float value = curve.fallback;
                if (auto it = globals.find(curve.name); it != globals.end()) value = it->second;
                if (local)
                    if (auto it = local->find(curve.name); it != local->end()) value = it->second;
                const auto point = curve.Evaluate(value);
                db += point.gainDb;
                pitch += point.semitones;
            }
        }
        info.gain = gain * std::pow(10.f, std::clamp(db, -96.f, 24.f) / 20.f);
        info.pitch = std::exp2(std::clamp(pitch, -24.f, 24.f) / 12.f);
    }
};

struct Variation
{
    using Pool = std::vector<std::size_t>;
    struct History
    {
        std::uint64_t random{};
        std::size_t next{}, size{};
        std::array<std::size_t, 16> recent{};

        // Stable sequence across standard libraries and interleaved emitters.
        double Unit()
        {
            auto x = (random += 0x9e3779b97f4a7c15ULL);
            x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
            x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
            return double((x ^ (x >> 31)) >> 11) * 0x1p-53;
        }
    };
    struct Selection
    {
        std::size_t pool{}, index{};
        History history;
        Modulation modulation;
    };
    std::vector<Pool> pools;
    std::map<std::string, std::size_t> choices;
    std::map<std::pair<AudioObjectId, std::size_t>, History> history;
    std::vector<float> weights;
    std::array<float, 2> db{}, pitch{};
    std::uint64_t seed{};
    std::size_t exclude{};
    bool random{};
    std::shared_ptr<const Curves> curves;

    static float Number(const Json& value, float low, float high)
    {
        if (!value.is_number()) throw std::runtime_error("Expected numeric variation value");
        const float x = value.get<float>();
        if (!std::isfinite(x) || x < low || x > high) throw std::runtime_error("Variation value out of range");
        return x;
    }
    static std::array<float, 2> Range(const Json& j, const char* field, float low, float high)
    {
        if (!j.contains(field)) return {};
        const auto& a = j.at(field);
        if (!a.is_array() || a.size() != 2) throw std::runtime_error("Expected [min,max]");
        const float first = Number(a.at(0), low, high);
        return {first, Number(a.at(1), first, high)};
    }

    void Load(const Json& j, const std::string& name, std::size_t count, bool selector, std::uint64_t base)
    {
        seed = base;
        for (const unsigned char c : name) seed = (seed ^ c) * 1099511628211ULL;
        const auto mode = j.value("selection", std::string("sequence"));
        random = mode == "random";
        if (!random && mode != "sequence") throw std::runtime_error("Unknown clip selection mode");
        if (j.contains("noRepeat"))
        {
            const auto& n = j.at("noRepeat");
            if (!random || !n.is_number_unsigned() || n > 16) throw std::runtime_error("Invalid noRepeat");
            exclude = n.get<std::size_t>();
        }
        weights.assign(count, 1.f);
        if (j.contains("weights"))
        {
            const auto& w = j.at("weights");
            if (!random || !w.is_array() || w.size() != count) throw std::runtime_error("Expected one weight per clip");
            for (std::size_t i = 0; i < count; ++i) weights[i] = Number(w.at(i), 0.000001f, 1000000.f);
        }
        db = Range(j, "gainDbRange", -96, 24);
        pitch = Range(j, "pitchSemitones", -24, 24);
        if (!selector)
        {
            if (j.contains("choices")) throw std::runtime_error("choices requires selector");
            pools.emplace_back(count);
            std::iota(pools.back().begin(), pools.back().end(), std::size_t{});
        }
        else
        {
            const auto& groups = j.at("choices");
            if (!groups.is_object() || groups.empty()) throw std::runtime_error("Missing choice pools");
            for (const auto& [key, clips] : groups.items())
            {
                if (key.empty() || clips.empty()) throw std::runtime_error("Empty choice pool");
                auto& pool = pools.emplace_back();
                for (const auto& entry : clips)
                {
                    if (!entry.is_number_unsigned() || entry >= count || clips.is_object())
                        throw std::runtime_error("Invalid choice index");
                    const auto idx = entry.get<std::size_t>();
                    if (std::find(pool.begin(), pool.end(), idx) != pool.end())
                        throw std::runtime_error("Duplicate index in choice pool");
                    pool.push_back(idx);
                }
                choices.emplace(key, pools.size() - 1);
            }
        }
        if (!j.contains("parameters")) return;
        const auto& params = j.at("parameters");
        if (!params.is_object() || params.size() > 8) throw std::runtime_error("Invalid parameter map");
        auto parsed = std::make_shared<Curves>();
        for (const auto& [key, binding] : params.items())
        {
            const auto& points = binding.at("points");
            if (key.empty() || !points.is_array() || points.size() < 2 || points.size() > 64)
                throw std::runtime_error("Invalid parameter curve");
            auto& curve = parsed->emplace_back();
            curve.name = key;
            if (binding.contains("default")) curve.fallback = Number(binding.at("default"), -1.e9f, 1.e9f);
            for (const auto& p : points)
            {
                if (!p.is_array() || p.size() != 3) throw std::runtime_error("Expected [input, dB, semitones]");
                const auto input = Number(p.at(0), -1.e9f, 1.e9f);
                if (!curve.points.empty() && input <= curve.points.back().input)
                    throw std::runtime_error("Parameter inputs must increase");
                curve.points.push_back({input, Number(p.at(1), -96, 24), Number(p.at(2), -24, 24)});
            }
        }
        curves = parsed;
    }

    // Work on a copy. Only accepted playback consumes a draw.
    bool Select(AudioObjectId owner, const std::string* value, Selection& out) const
    {
        if (!choices.empty())
        {
            auto it = value ? choices.find(*value) : choices.end();
            if (it == choices.end()) it = choices.find("Default");
            if (it == choices.end()) return false;
            out.pool = it->second;
        }
        const auto& pool = pools[out.pool];
        auto& state = out.history;
        const auto prior = history.find({owner, out.pool});
        if (prior != history.end()) state = prior->second;
        else state.random = seed ^ (std::uint64_t(owner) * 0xd6e8feb86659fd93ULL) ^ (out.pool * 0x94d049bb133111ebULL);
        if (random)
        {
            const auto allowed = [&](std::size_t index) {
                const auto end = state.recent.begin() + state.size;
                return std::find(state.recent.begin(), end, index) == end;
            };
            double total = 0;
            for (auto i : pool) if (allowed(i)) total += weights[i];
            double pick = total * state.Unit();
            for (auto i : pool)
            {
                if (!allowed(i)) continue;
                out.index = i;
                if ((pick -= weights[i]) < 0) break;
            }
            state.size = std::min({state.size + 1, exclude, pool.size() - 1});
            if (state.size)
            {
                for (auto i = state.size - 1; i > 0; --i) state.recent[i] = state.recent[i-1];
                state.recent[0] = out.index;
            }
        }
        else
        {
            out.index = pool[state.next];
            state.next = (state.next + 1) % pool.size();
        }
        out.modulation = {curves, std::lerp(db[0], db[1], float(state.Unit())),
                          std::lerp(pitch[0], pitch[1], float(state.Unit()))};
        return true;
    }

    void Commit(AudioObjectId owner, const Selection& selected)
    {
        const auto key = std::make_pair(owner, selected.pool);
        if (history.size() >= kMaxAudioObjects && !history.contains(key)) history.erase(history.begin());
        history[key] = selected.history;
    }

    void Forget(AudioObjectId owner)
    {
        auto it = history.lower_bound({owner, 0});
        while (it != history.end() && it->first.first == owner) it = history.erase(it);
    }
};
} // namespace SagaEngine::Audio::Detail
