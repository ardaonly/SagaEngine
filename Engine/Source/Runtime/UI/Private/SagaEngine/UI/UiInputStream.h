// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/UI/RuntimeUiBootstrapper.h"
#include <array>
#include <map>

namespace SagaEngine::UI
{
/// Tracks only controls that are down. Each context has one independent stream.
class UiInputStream
{
public:
    const UiInputFrameResult& Route(UiRuntimeContext& ui, IUiBackend& backend,
        const Input::RawInputFrame& raw, const UiInputFrameOptions& options);

private:
    template<class T>
    static void Append(Input::RawInputFrame& frame, Input::RawInputFrame::DesktopEvent::Type type,
                       std::vector<T>& stream, const T& sample)
    {
        frame.desktopOrder->push_back({type, stream.size()});
        stream.push_back(sample);
    }

    void Dispatch(UiRuntimeContext& ui);
    void FinishNavigation(UiRuntimeContext& ui, IUiBackend& backend,
        const UiInputFrameOptions& options, std::uint64_t time);
    void RoutePad(UiRuntimeContext& ui, IUiBackend& backend, const Input::RawInputFrame& raw,
        Input::RawInputFrame::DesktopEvent sample, const UiInputFrameOptions& options);
    void ReconcilePads(bool capture, std::uint64_t time);
    void Reconcile(UiRuntimeContext& ui, IUiBackend& backend, const UiInputCaptureState& capture,
        const UiInputFrameOptions& options, std::uint64_t time);

    enum class Owner { None, Gameplay, Ui, Suppressed };
    struct Press
    {
        Owner owner = Owner::None;
        UiDocumentHandle document = UiDocumentHandle::kInvalid;
    };
    std::array<Press, static_cast<std::size_t>(Input::KeyCode::COUNT)> keys_{};
    std::array<Press, static_cast<std::size_t>(Input::MouseButton::COUNT)> buttons_{};
    struct Pad
    {
        std::array<Owner, static_cast<std::size_t>(Input::GamepadButton::COUNT)> buttons{};
        struct Axis
        {
            Owner owner = Owner::None;
            int direction = 0;
            bool displaced = false;
        };
        std::array<Axis, static_cast<std::size_t>(Input::GamepadAxis::COUNT)> axes{};
    };
    std::map<Input::DeviceId, Pad> pads_;
    Input::DeviceId lastPad_ = Input::kInvalidDeviceId;
    struct Contact
    {
        uint64_t surface = 0, finger = 0;
        Press press;
    };
    std::array<Contact, 40> touches_{};
    bool gameplayTouch_ = false;
    void RouteTouch(UiRuntimeContext& ui, IUiBackend& backend, const Input::RawTouchEvent& event,
                    const UiInputFrameOptions& options);
    void CancelTouch(IUiBackend& backend, Contact& touch, uint64_t time);
    UiInputFrameResult result_;
};
} // namespace SagaEngine::UI
