// SPDX-License-Identifier: MPL-2.0
#include "RuntimeGraphics.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace SagaRuntimeApp
{
namespace
{
namespace Scripting = SagaEngine::Scripting;
namespace Scene = SagaEngine::Render::Scene;
using Setting = Scripting::ScriptLookSetting;

constexpr std::size_t At(const Setting setting) noexcept { return static_cast<std::size_t>(setting); }

/// Some settings are seen as ratios or as shifts of warmth, so halfway
/// between two of them is not their average.
enum class Scale : std::uint8_t { Plain, Ratio, Warmth };

struct Range
{
    float low = 0.0f;
    float high = 1.0f;
    Scale scale = Scale::Plain;
};

/// A lens this small keeps everything sharp; the focus opens from here.
constexpr float kSharpFStop = 32.0f;

constexpr std::array<Range, RuntimeGraphics::kSettings> MakeRanges() noexcept
{
    std::array<Range, RuntimeGraphics::kSettings> ranges{};
    const auto color = [&ranges](const Setting first, const float low, const float high)
    {
        for (std::size_t channel = 0; channel < 3; ++channel) ranges[At(first) + channel] = {low, high, Scale::Plain};
    };
    color(Setting::SkyTop, 0.0f, 64.0f);
    color(Setting::SkyHorizon, 0.0f, 64.0f);
    color(Setting::SkyGround, 0.0f, 64.0f);
    ranges[At(Setting::SunSize)] = {0.0f, 60.0f, Scale::Plain};
    ranges[At(Setting::SunBrightness)] = {0.0f, 1000.0f, Scale::Plain};
    color(Setting::AmbientSky, 0.0f, 64.0f);
    color(Setting::AmbientGround, 0.0f, 64.0f);
    ranges[At(Setting::AmbientStrength)] = {0.0f, 64.0f, Scale::Plain};
    color(Setting::FogColor, 0.0f, 64.0f);
    ranges[At(Setting::FogDensity)] = {0.0f, 10.0f, Scale::Plain};
    ranges[At(Setting::FogHeightFalloff)] = {0.0f, 10.0f, Scale::Plain};
    ranges[At(Setting::FogHeight)] = {-100000.0f, 100000.0f, Scale::Plain};
    ranges[At(Setting::FogStart)] = {0.0f, 100000.0f, Scale::Plain};
    ranges[At(Setting::FogMaxOpacity)] = {0.0f, 1.0f, Scale::Plain};
    ranges[At(Setting::FogSunGlow)] = {0.0f, 0.9f, Scale::Plain};
    ranges[At(Setting::ExposureAutomatic)] = {0.0f, 1.0f, Scale::Plain};
    ranges[At(Setting::ExposureCompensation)] = {-16.0f, 16.0f, Scale::Plain};
    ranges[At(Setting::ExposureDarkest)] = {-16.0f, 24.0f, Scale::Plain};
    ranges[At(Setting::ExposureBrightest)] = {-16.0f, 24.0f, Scale::Plain};
    ranges[At(Setting::ExposureToDark)] = {0.01f, 100.0f, Scale::Plain};
    ranges[At(Setting::ExposureToBright)] = {0.01f, 100.0f, Scale::Plain};
    ranges[At(Setting::Temperature)] = {1500.0f, 15000.0f, Scale::Warmth};
    ranges[At(Setting::Tint)] = {-1.0f, 1.0f, Scale::Plain};
    ranges[At(Setting::Saturation)] = {0.0f, 4.0f, Scale::Plain};
    ranges[At(Setting::Contrast)] = {0.0f, 4.0f, Scale::Plain};
    color(Setting::Highlights, 0.0f, 16.0f);
    color(Setting::Shadows, -1.0f, 1.0f);
    color(Setting::Midtones, 0.1f, 10.0f);
    ranges[At(Setting::Bloom)] = {0.0f, 1.0f, Scale::Plain};
    ranges[At(Setting::Vignette)] = {0.0f, 1.0f, Scale::Plain};
    ranges[At(Setting::Grain)] = {0.0f, 1.0f, Scale::Plain};
    ranges[At(Setting::ColorFringe)] = {0.0f, 1.0f, Scale::Plain};
    ranges[At(Setting::FocusDistance)] = {0.1f, 100000.0f, Scale::Ratio};
    ranges[At(Setting::FocusFStop)] = {0.7f, kSharpFStop, Scale::Ratio};
    ranges[At(Setting::MotionBlur)] = {0.0f, 1.0f, Scale::Plain};
    return ranges;
}
constexpr auto kRanges = MakeRanges();

[[nodiscard]] float ToScale(const std::size_t setting, const float value) noexcept
{
    const auto& range = kRanges[setting];
    const float kept = std::clamp(value, range.low, range.high);
    if (range.scale == Scale::Ratio) return std::log2(kept);
    return range.scale == Scale::Warmth ? 1.0e6f / kept : kept;
}

[[nodiscard]] float FromScale(const std::size_t setting, const float value) noexcept
{
    const auto& range = kRanges[setting];
    const float plain = range.scale == Scale::Ratio ? std::exp2(value)
        : range.scale == Scale::Warmth ? 1.0e6f / std::max(value, 1.0f) : value;
    return std::clamp(plain, range.low, range.high);
}

constexpr float kDegrees = std::numbers::pi_v<float> / 180.0f;

[[nodiscard]] RuntimeGraphics::Values ReadLook(const Scene::RenderEnvironmentData& look) noexcept
{
    RuntimeGraphics::Values values{};
    const auto color = [&values](const Setting first, const RuntimeGraphics::Vec3& from)
    {
        values[At(first)] = from.x;
        values[At(first) + 1] = from.y;
        values[At(first) + 2] = from.z;
    };
    const auto one = [&values](const Setting setting, const float value) { values[At(setting)] = value; };
    color(Setting::SkyTop, look.sky.zenithColor);
    color(Setting::SkyHorizon, look.sky.horizonColor);
    color(Setting::SkyGround, look.sky.groundColor);
    one(Setting::SunSize, 2.0f * std::acos(std::clamp(look.sky.sunDiskSize, -1.0f, 1.0f)) / kDegrees);
    one(Setting::SunBrightness, look.sky.sunDiskIntensity);
    color(Setting::AmbientSky, look.hemisphere.skyColor);
    color(Setting::AmbientGround, look.hemisphere.groundColor);
    one(Setting::AmbientStrength, look.hemisphere.intensity);
    one(Setting::FogDensity, look.fog.enabled ? look.fog.density : 0.0f);
    one(Setting::FogHeightFalloff, look.fog.heightFalloff);
    one(Setting::FogHeight, look.fog.baseHeight);
    one(Setting::FogStart, look.fog.startDistance);
    one(Setting::FogMaxOpacity, look.fog.maxOpacity);
    one(Setting::FogSunGlow, look.fog.anisotropy);
    const auto& post = look.post;
    one(Setting::ExposureAutomatic, post.exposureMode == Scene::ExposureMode::Auto ? 1.0f : 0.0f);
    one(Setting::ExposureDarkest, post.autoExposureMinEv);
    one(Setting::ExposureBrightest, post.autoExposureMaxEv);
    one(Setting::ExposureToDark, post.adaptationSpeedDarker);
    one(Setting::ExposureToBright, post.adaptationSpeedBrighter);
    const auto& grading = post.colorGrading;
    one(Setting::Temperature, grading.temperature);
    one(Setting::Tint, grading.tint);
    one(Setting::Saturation, grading.saturation);
    one(Setting::Contrast, grading.contrast);
    color(Setting::Highlights, grading.slope);
    color(Setting::Shadows, grading.offset);
    color(Setting::Midtones, grading.power);
    one(Setting::Bloom, post.bloomIntensity);
    one(Setting::Vignette, post.lens.vignette);
    one(Setting::Grain, post.lens.grain);
    one(Setting::ColorFringe, post.lens.chromaticAberration);
    one(Setting::FocusDistance, post.depthOfField.focusDistance);
    one(Setting::FocusFStop, post.depthOfField.enabled ? post.depthOfField.fStop : kSharpFStop);
    one(Setting::MotionBlur, post.motionBlur.enabled ? post.motionBlur.shutter : 0.0f);
    return values;
}

void WriteLook(const RuntimeGraphics::Values& values, Scene::RenderEnvironmentData& look) noexcept
{
    const auto color = [&values](const Setting first)
    { return RuntimeGraphics::Vec3{values[At(first)], values[At(first) + 1], values[At(first) + 2]}; };
    const auto one = [&values](const Setting setting) { return values[At(setting)]; };
    look.sky.zenithColor = color(Setting::SkyTop);
    look.sky.horizonColor = color(Setting::SkyHorizon);
    look.sky.groundColor = color(Setting::SkyGround);
    look.sky.sunDiskSize = std::cos(one(Setting::SunSize) * 0.5f * kDegrees);
    look.sky.sunDiskIntensity = one(Setting::SunSize) > 0.0f ? one(Setting::SunBrightness) : 0.0f;
    look.hemisphere.skyColor = color(Setting::AmbientSky);
    look.hemisphere.groundColor = color(Setting::AmbientGround);
    look.hemisphere.intensity = one(Setting::AmbientStrength);
    look.fog.color = color(Setting::FogColor);
    look.fog.density = one(Setting::FogDensity);
    look.fog.enabled = look.fog.density > 0.0f;
    look.fog.heightFalloff = one(Setting::FogHeightFalloff);
    look.fog.baseHeight = one(Setting::FogHeight);
    look.fog.startDistance = one(Setting::FogStart);
    look.fog.maxOpacity = one(Setting::FogMaxOpacity);
    look.fog.anisotropy = one(Setting::FogSunGlow);
    auto& post = look.post;
    const float stops = one(Setting::ExposureCompensation);
    if (one(Setting::ExposureAutomatic) >= 0.5f)
    {
        post.exposureMode = Scene::ExposureMode::Auto;
        post.exposureCompensation += stops;
    }
    else
    {
        post.exposureMode = Scene::ExposureMode::Manual;
        post.exposure *= std::exp2(stops);
    }
    post.autoExposureMinEv = std::min(one(Setting::ExposureDarkest), one(Setting::ExposureBrightest));
    post.autoExposureMaxEv = std::max(one(Setting::ExposureDarkest), one(Setting::ExposureBrightest));
    post.adaptationSpeedDarker = one(Setting::ExposureToDark);
    post.adaptationSpeedBrighter = one(Setting::ExposureToBright);
    auto& grading = post.colorGrading;
    grading.enabled = true;
    grading.temperature = one(Setting::Temperature);
    grading.tint = one(Setting::Tint);
    grading.saturation = one(Setting::Saturation);
    grading.contrast = one(Setting::Contrast);
    grading.slope = color(Setting::Highlights);
    grading.offset = color(Setting::Shadows);
    grading.power = color(Setting::Midtones);
    post.bloomIntensity = one(Setting::Bloom);
    post.lens.vignette = one(Setting::Vignette);
    post.lens.grain = one(Setting::Grain);
    post.lens.chromaticAberration = one(Setting::ColorFringe);
    post.depthOfField.focusDistance = one(Setting::FocusDistance);
    post.depthOfField.fStop = one(Setting::FocusFStop);
    post.depthOfField.enabled = post.depthOfField.fStop < kSharpFStop * 0.98f;
    post.motionBlur.shutter = one(Setting::MotionBlur);
    post.motionBlur.enabled = post.motionBlur.shutter > 0.001f;
}

/// How far a change is, from 0 to 1, starting and ending gently.
[[nodiscard]] float Progress(const float passed, const float seconds) noexcept
{
    if (!(seconds > 0.0f) || passed >= seconds) return 1.0f;
    const float share = passed / seconds;
    return share * share * (3.0f - 2.0f * share);
}

[[nodiscard]] float Mix(const float from, const float to, const float share) noexcept
{ return from + (to - from) * share; }

[[nodiscard]] float Seconds(const float value) noexcept { return std::clamp(value, 0.0f, 3600.0f); }
} // namespace

void RuntimeGraphics::Look::Over(const Look& other, const float amount) noexcept
{
    for (std::size_t index = 0; index < kSettings; ++index)
    {
        const float kept = 1.0f - other.weight[index] * amount;
        value[index] = value[index] * kept + other.value[index] * amount;
        weight[index] = weight[index] * kept + other.weight[index] * amount;
    }
}

std::optional<RuntimeGraphics::Look> RuntimeGraphics::Read(
    const std::span<const float> values, const std::span<const float> weights)
{
    if (values.size() != kSettings || weights.size() != kSettings) return std::nullopt;
    Look look;
    for (std::size_t index = 0; index < kSettings; ++index)
    {
        if (!(weights[index] > 0.0f)) continue;
        look.weight[index] = std::min(weights[index], 1.0f);
        look.value[index] = ToScale(index, values[index]) * look.weight[index];
    }
    return look;
}

void RuntimeGraphics::Begin(const Look& look, const float seconds, const bool replace) noexcept
{
    for (std::size_t index = 0; index < kSettings; ++index)
    {
        if (!replace && look.weight[index] == 0.0f) continue;
        auto& change = game_[index];
        const float share = Progress(change.passed, change.seconds);
        change = {Mix(change.from, change.to, share), Mix(change.fromWeight, change.toWeight, share),
            look.value[index], look.weight[index], 0.0f, seconds};
    }
    gameInUse_ = true;
}

bool RuntimeGraphics::Command(const Scripting::ScriptGraphicsRequest& request, std::array<float, 4>& result)
{
    const auto& numbers = request.numbers;
    switch (request.operation)
    {
    case Operation::Apply:
    case Operation::Change:
    {
        const auto look = Read(request.values, request.weights);
        if (!look) return false;
        Begin(*look, Seconds(numbers[0]), request.operation == Operation::Apply);
        return true;
    }
    case Operation::Clear: Begin({}, Seconds(numbers[0]), true); return true;
    case Operation::AddVolume:
    {
        const auto look = Read(request.values, request.weights);
        if (!look || !request.entity.IsValid() || numbers[0] < 0.0f) return false;
        Volume volume{nextVolume_, request.entity, *look, numbers[0], numbers[1], std::clamp(numbers[2], 0.0f, 1.0f)};
        const auto after = std::upper_bound(volumes_.begin(), volumes_.end(), volume.priority,
            [](const float priority, const Volume& other) { return priority < other.priority; });
        volumes_.insert(after, std::move(volume));
        result[0] = static_cast<float>(nextVolume_++);
        return true;
    }
    case Operation::WeighVolume:
    {
        const auto found = std::find_if(volumes_.begin(), volumes_.end(),
            [&](const Volume& volume) { return volume.id == request.volume; });
        if (found == volumes_.end()) return true;
        found->weight = std::clamp(numbers[0], 0.0f, 1.0f);
        result[0] = 1.0f;
        return true;
    }
    case Operation::RemoveVolume:
        result[0] = std::erase_if(volumes_,
            [&](const Volume& volume) { return volume.id == request.volume; }) > 0 ? 1.0f : 0.0f;
        return true;
    case Operation::Focus:
    {
        if (!(numbers[0] > 0.0f) || (!request.entity.IsValid() && !(numbers[2] > 0.0f))) return false;
        Focus next;
        next.entity = request.entity;
        next.distance = request.entity.IsValid() ? 0.0f : numbers[2];
        next.seconds = Seconds(numbers[1]);
        const auto stop = At(Setting::FocusFStop);
        next.amount.seconds = next.seconds;
        next.amount.toWeight = 1.0f;
        next.amount.to = ToScale(stop, numbers[0]);
        next.amount.from = next.amount.to;
        if (focus_)
        {
            // From one thing to the next, as a camera operator pulls focus.
            const float share = Progress(focus_->amount.passed, focus_->amount.seconds);
            next.from = focus_->current;
            next.amount.from = Mix(focus_->amount.from, focus_->amount.to, share);
            next.amount.fromWeight = Mix(focus_->amount.fromWeight, focus_->amount.toWeight, share);
        }
        focus_ = next;
        return true;
    }
    case Operation::StopFocus:
        if (!focus_ || focus_->leaving) return true;
        {
            auto& amount = focus_->amount;
            const float share = Progress(amount.passed, amount.seconds);
            amount = {Mix(amount.from, amount.to, share), Mix(amount.fromWeight, amount.toWeight, share),
                Mix(amount.from, amount.to, share), 0.0f, 0.0f, Seconds(numbers[0])};
            focus_->leaving = true;
        }
        result[0] = 1.0f;
        return true;
    case Operation::SetPlayer: return Setting(static_cast<int>(numbers[0]), numbers[1]);
    case Operation::GetPlayer:
        switch (static_cast<Scripting::ScriptPlayerGraphics>(static_cast<int>(numbers[0])))
        {
        case Scripting::ScriptPlayerGraphics::Quality: result[0] = static_cast<float>(settings_.quality); return true;
        case Scripting::ScriptPlayerGraphics::RenderScale: result[0] = static_cast<float>(settings_.renderScale); return true;
        case Scripting::ScriptPlayerGraphics::VSync: result[0] = settings_.vsync ? 1.0f : 0.0f; return true;
        case Scripting::ScriptPlayerGraphics::Fullscreen: result[0] = settings_.fullscreen ? 1.0f : 0.0f; return true;
        case Scripting::ScriptPlayerGraphics::Recommended: result[0] = static_cast<float>(recommended_); return true;
        }
        return false;
    }
    return false;
}

bool RuntimeGraphics::Setting(const int setting, const float value) noexcept
{
    auto next = settings_;
    switch (static_cast<Scripting::ScriptPlayerGraphics>(setting))
    {
    case Scripting::ScriptPlayerGraphics::Quality:
        if (value < 0.0f || value > static_cast<float>(RuntimeQualityPreset::Ultra)) return false;
        next.quality = static_cast<RuntimeQualityPreset>(static_cast<int>(value));
        break;
    case Scripting::ScriptPlayerGraphics::RenderScale:
        next.renderScale = static_cast<std::uint32_t>(std::lround(std::clamp(value, 50.0f, 100.0f)));
        break;
    case Scripting::ScriptPlayerGraphics::VSync: next.vsync = value != 0.0f; break;
    case Scripting::ScriptPlayerGraphics::Fullscreen:
        next.fullscreen = value != 0.0f;
        next.fullscreenChosen = true;
        break;
    default: return false;
    }
    if (next == settings_) return true;
    settings_ = next;
    settingsChanged_ = true;
    return true;
}

void RuntimeGraphics::ShowSettings(const RuntimeGraphicsSettings& settings, const RuntimeQualityPreset recommended) noexcept
{
    // What a script chose before the game was drawn still holds.
    if (!settingsChanged_) settings_ = settings;
    recommended_ = recommended;
}

std::optional<RuntimeGraphicsSettings> RuntimeGraphics::TakeSettings() noexcept
{
    if (!std::exchange(settingsChanged_, false)) return std::nullopt;
    return settings_;
}

void RuntimeGraphics::Reset()
{
    game_ = {};
    gameInUse_ = false;
    volumes_.clear();
    focus_.reset();
}

bool RuntimeGraphics::LookInUse() const noexcept { return gameInUse_ || !volumes_.empty() || focus_.has_value(); }

float RuntimeGraphics::Share(const Volume& volume, const Box& box, const Vec3& camera) noexcept
{
    const auto turned = camera - box.center;
    const auto local = box.rotation.Conjugate().Rotate(turned);
    const Vec3 outside{std::max(std::fabs(local.x) - box.half.x, 0.0f), std::max(std::fabs(local.y) - box.half.y, 0.0f),
        std::max(std::fabs(local.z) - box.half.z, 0.0f)};
    const float distance = std::sqrt(outside.x * outside.x + outside.y * outside.y + outside.z * outside.z);
    if (distance <= 0.0f) return volume.weight;
    return volume.blend > 0.0f ? volume.weight * std::max(1.0f - distance / volume.blend, 0.0f) : 0.0f;
}

void RuntimeGraphics::AdvanceFocus(Look& look, const Vec3& camera, const Vec3& forward, const float seconds,
    const Locate& locate)
{
    auto& focus = *focus_;
    if (focus.entity.IsValid())
    {
        if (const auto place = locate(focus.entity))
        {
            // The lens focuses on a plane across the view.
            const auto to = place->box.center - camera;
            focus.distance = std::max(to.x * forward.x + to.y * forward.y + to.z * forward.z, 0.1f);
        }
        else if (!focus.leaving)
        {
            std::array<float, 4> ignored{};
            (void)Command({Operation::StopFocus, {}, 0, {0.3f}, {}, {}}, ignored);
        }
    }
    focus.passed += seconds;
    focus.amount.passed += seconds;
    const auto at = At(Setting::FocusDistance);
    const float target = ToScale(at, focus.distance > 0.0f ? focus.distance : 10.0f);
    const float start = focus.from > 0.0f ? ToScale(at, focus.from) : target;
    focus.current = FromScale(at, Mix(start, target, Progress(focus.passed, focus.seconds)));
    const float share = Progress(focus.amount.passed, focus.amount.seconds);
    const float weight = Mix(focus.amount.fromWeight, focus.amount.toWeight, share);
    if (focus.leaving && weight <= 0.0f)
    {
        focus_.reset();
        return;
    }
    Look lens;
    lens.weight[at] = weight;
    lens.value[at] = ToScale(at, focus.current) * weight;
    const auto stop = At(Setting::FocusFStop);
    lens.weight[stop] = weight;
    lens.value[stop] = Mix(focus.amount.from, focus.amount.to, share) * weight;
    look.Over(lens, 1.0f);
}

void RuntimeGraphics::ApplyLook(Scene::RenderEnvironmentData& environment, const Vec3& camera, const Vec3& forward,
    const float seconds, const Locate& locate)
{
    if (!LookInUse()) return;
    const float step = std::max(seconds, 0.0f);
    Look look;
    bool asked = false;
    for (std::size_t index = 0; index < kSettings; ++index)
    {
        auto& change = game_[index];
        change.passed = std::min(change.passed + step, change.seconds);
        asked = asked || change.toWeight > 0.0f || change.passed < change.seconds;
        const float share = Progress(change.passed, change.seconds);
        look.value[index] = Mix(change.from, change.to, share);
        look.weight[index] = Mix(change.fromWeight, change.toWeight, share);
    }
    gameInUse_ = asked;
    std::erase_if(volumes_, [&](const Volume& volume) { return !locate(volume.entity); });
    for (const auto& volume : volumes_)
        if (const auto place = locate(volume.entity); place && place->active)
            look.Over(volume.look, Share(volume, place->box, camera));
    if (focus_) AdvanceFocus(look, camera, forward, step, locate);

    auto values = ReadLook(environment);
    const auto blended = [&](const std::size_t index, const float base)
    { return FromScale(index, ToScale(index, base) * (1.0f - look.weight[index]) + look.value[index]); };
    for (std::size_t index = 0; index < kSettings; ++index)
    {
        // What nobody asked for stays the scene's own.
        if (look.weight[index] > 0.0f) values[index] = blended(index, values[index]);
    }
    // Fog without a color of its own takes the sky's at the horizon, so the
    // far end of the ground still meets the sky.
    for (std::size_t channel = 0; channel < 3; ++channel)
    {
        const auto fog = At(Setting::FogColor) + channel;
        values[fog] = blended(fog, values[At(Setting::SkyHorizon) + channel]);
    }
    // How far away the focus is has no halfway between the scene's own, which
    // has none, and a profile's.
    const auto distance = At(Setting::FocusDistance);
    if (look.weight[distance] > 0.0f)
        values[distance] = FromScale(distance, look.value[distance] / look.weight[distance]);
    WriteLook(values, environment);
}
} // namespace SagaRuntimeApp
