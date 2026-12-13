// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Input/Touch/TouchGestures.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace SagaEngine::Input
{
namespace
{
AxisValue Delta(AxisValue a, AxisValue b) { return {a.x - b.x, a.y - b.y}; }
AxisValue Center(AxisValue a, AxisValue b) { return {(a.x + b.x) * .5f, (a.y + b.y) * .5f}; }
float Length(AxisValue a) { return std::sqrt(a.LengthSquared()); }
uint64_t Us(uint32_t ms) { return uint64_t{ms} * 1000; }
}

bool TouchGestures::Configure(TouchSettings settings) noexcept
{
    if (contacts_ || !settings.tapMs || !settings.doubleTapMs || settings.longPressMs <= settings.tapMs ||
        !settings.swipeMs || !(settings.slop > 0 && settings.slop < settings.swipeDistance &&
        settings.swipeDistance <= 1 && settings.doubleTapRadius >= settings.slop &&
        settings.doubleTapRadius <= 1 && settings.dragRange > settings.slop && settings.dragRange <= 1))
        return false;
    Cancel();
    settings_ = settings;
    return true;
}

void TouchGestures::Cancel() noexcept
{
    surfaces_ = {};
    contacts_ = 0;
    now_ = 0;
}

TouchGestures::Surface* TouchGestures::Locate(const RawTouchEvent& event) noexcept
{
    Surface* spare = nullptr;
    for (auto& s : surfaces_)
    {
        if (s.id == event.surface && (s.count || s.tapped)) return &s;
        if (!s.count && (!spare || !s.tapped || s.last < spare->last)) spare = &s;
    }
    if (!spare || event.phase != TouchPhase::Down) return nullptr;
    *spare = {};
    spare->id = event.surface;
    return spare;
}

bool TouchGestures::AdvanceTime(uint64_t time) noexcept
{
    now_ = std::max(now_, time);
    bool changed = false;
    for (auto& s : surfaces_)
    {
        if (s.tapped && now_ - s.tapTime > Us(settings_.doubleTapMs)) s.tapped = false;
        if (s.count == 1 && !s.suppressed && !s.moved && !s.held &&
            now_ - s.started >= Us(settings_.longPressMs))
        {
            s.held = true;
            s.tapped = false;
            changed = true;
        }
    }
    return changed;
}

TouchResult TouchGestures::Process(const RawTouchEvent& e) noexcept
{
    using P = TouchPhase;
    using B = TouchButton;
    if (e.phase == P::CancelAll)
    {
        Cancel();
        return {true, true};
    }
    if (e.phase > P::CancelAll) return {};
    auto* surface = Locate(e);
    if (!surface) return {};
    auto& s = *surface;
    auto* end = s.fingers.data() + s.count;
    auto* finger = std::find_if(s.fingers.data(), end, [&](const auto& f) { return f.id == e.finger; });
    if ((finger != end) == (e.phase == P::Down)) return {};
    const bool valid = std::isfinite(e.x) && std::isfinite(e.y) && std::isfinite(e.pressure);
    if (!valid && e.phase == P::Down) return {};
    now_ = std::max(now_, e.timestampUs);
    s.last = now_;
    if (e.phase == P::Down && !s.count)
    {
        const auto edge = std::min(e.windowWidth, e.windowHeight);
        const float scale = edge > 0 ? static_cast<float>(edge) : 1.f;
        s.scale = edge > 0 ? AxisValue{e.windowWidth / scale, e.windowHeight / scale} : AxisValue{1, 1};
        s.started = now_;
        s.moved = s.paired = s.suppressed = s.held = false;
    }
    const AxisValue point{std::clamp(e.x, 0.f, 1.f) * s.scale.x, std::clamp(e.y, 0.f, 1.f) * s.scale.y};
    if (e.phase == P::Down)
    {
        if (s.count == kMaxContacts) return {};
        s.fingers[s.count++] = {e.finger, point, point};
        ++contacts_;
        if (s.count == 1) return {true};
        s.held = s.tapped = false;
        if (s.count == 2 && !s.suppressed)
        {
            // Pinch and rotation are relative to the instant the second finger lands.
            s.paired = true;
            s.fingers[0].start = s.fingers[0].point;
        }
        else s.suppressed = true;
        return {true, true};
    }

    const bool cancel = !valid || e.phase == P::Cancel;
    if (cancel)
    {
        s.held = s.tapped = false;
        s.suppressed = true;
    }
    else
    {
        finger->point = point;
        if (Length(Delta(point, finger->start)) > settings_.slop) s.moved = true;
        if (e.phase == P::Move) return {true};
    }

    TouchResult result{true, cancel};
    if (!s.suppressed && !s.paired)
    {
        const auto elapsed = now_ - s.started;
        const auto delta = Delta(point, finger->start);
        if (!s.moved && !s.held && elapsed <= Us(settings_.tapMs))
        {
            const bool twice = s.tapped && now_ - s.tapTime <= Us(settings_.doubleTapMs) &&
                               Length(Delta(point, s.tapPoint)) <= settings_.doubleTapRadius;
            result.pulse = twice ? B::DoubleTap : B::Tap;
            s.tapped = !twice;
            s.tapTime = now_;
            s.tapPoint = point;
        }
        else
        {
            s.tapped = false;
            if (!s.held && elapsed <= Us(settings_.swipeMs) && Length(delta) >= settings_.swipeDistance)
            {
                if (std::abs(delta.x) >= std::abs(delta.y)) result.pulse = delta.x < 0 ? B::SwipeLeft : B::SwipeRight;
                else result.pulse = delta.y < 0 ? B::SwipeUp : B::SwipeDown;
            }
        }
    }
    if (s.paired) s.suppressed = true;
    *finger = s.fingers[--s.count];
    --contacts_;
    s.held = false;
    return result;
}

bool TouchGestures::Down(TouchButton button) const noexcept
{
    if (!contacts_) return false;
    for (const auto& s : surfaces_)
        if (s.count == 1 && !s.suppressed &&
            (button == TouchButton::Contact || (button == TouchButton::LongPress && s.held))) return true;
    return false;
}

AxisValue TouchGestures::Axis(TouchAxis axis) const noexcept
{
    AxisValue strongest{};
    for (const auto& s : surfaces_)
    {
        if (!s.count || s.suppressed) continue;
        const auto& a = s.fingers[0];
        const auto& b = s.fingers[1];
        AxisValue value{};
        if (axis == TouchAxis::Drag || axis == TouchAxis::Pan)
        {
            if (axis == TouchAxis::Drag && s.count == 1 && s.moved) value = Delta(a.point, a.start);
            if (axis == TouchAxis::Pan && s.count == 2)
                value = Delta(Center(a.point, b.point), Center(a.start, b.start));
            const float divisor = std::max(settings_.dragRange, Length(value));
            value = {value.x / divisor, value.y / divisor};
        }
        else if (s.count == 2)
        {
            const auto start = Delta(b.start, a.start);
            const auto current = Delta(b.point, a.point);
            const float distance = Length(start);
            if (distance < settings_.slop) continue;
            if (axis == TouchAxis::Pinch)
                value.x = std::clamp(Length(current) / distance - 1.f, -1.f, 1.f);
            if (axis == TouchAxis::Rotate && Length(current) >= settings_.slop)
                value.x = std::atan2(start.x * current.y - start.y * current.x,
                                     start.x * current.x + start.y * current.y) / std::numbers::pi_v<float>;
        }
        if (value.LengthSquared() > strongest.LengthSquared()) strongest = value;
    }
    return strongest;
}
} // namespace SagaEngine::Input
