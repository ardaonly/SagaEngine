// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Input/Frames/RawInputFrame.h"
#include "SagaEngine/Input/Mapping/InputAction.h"

#include <array>
#include <cstddef>

namespace SagaEngine::Input
{
// Distances are fractions of the short window edge (unit square without extents).
struct TouchSettings
{
    uint32_t tapMs = 220, doubleTapMs = 300, longPressMs = 500, swipeMs = 450;
    float slop = .025f, doubleTapRadius = .06f, swipeDistance = .12f, dragRange = .20f;
};

struct TouchResult
{
    bool accepted = false;
    bool cancelled = false;
    TouchButton pulse = TouchButton::Unknown;
};

// Fixed storage per player. A second finger permanently retires the single-finger
// candidate. After a pair breaks all remaining fingers must lift before a new gesture.
class TouchGestures
{
public:
    static constexpr size_t kMaxSurfaces = 4, kMaxContacts = 10;
    [[nodiscard]] bool Configure(TouchSettings settings) noexcept;
    [[nodiscard]] TouchResult Process(const RawTouchEvent& event) noexcept;
    [[nodiscard]] bool AdvanceTime(uint64_t timestampUs) noexcept;
    void Cancel() noexcept;
    [[nodiscard]] bool Down(TouchButton button) const noexcept;
    [[nodiscard]] AxisValue Axis(TouchAxis axis) const noexcept;
    [[nodiscard]] size_t ContactCount() const noexcept { return contacts_; }

private:
    struct Contact
    {
        uint64_t id = 0;
        AxisValue start{}, point{};
    };
    struct Surface
    {
        uint64_t id = 0, started = 0, tapTime = 0, last = 0;
        std::array<Contact, kMaxContacts> fingers{};
        size_t count = 0;
        AxisValue scale{1, 1}, tapPoint{};
        bool moved = false, held = false, paired = false, suppressed = false, tapped = false;
    };
    [[nodiscard]] Surface* Locate(const RawTouchEvent& event) noexcept;
    TouchSettings settings_;
    std::array<Surface, kMaxSurfaces> surfaces_{};
    size_t contacts_ = 0;
    uint64_t now_ = 0;
};
} // namespace SagaEngine::Input
