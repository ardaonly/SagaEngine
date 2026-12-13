// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/UI/RuntimeUiBootstrapper.h"
#include <array>

namespace SagaEngine::UI
{
/// Tracks only controls that are down. Each context has one independent stream.
class UiInputStream
{
public:
    const UiInputFrameResult& Route(UiRuntimeContext& ui, IUiBackend& backend,
        const Input::RawInputFrame& raw, const UiInputFrameOptions& options);

private:
    void Dispatch(UiRuntimeContext& ui);
    void Reconcile(IUiBackend& backend, const UiInputCaptureState& capture,
        const UiInputFrameOptions& options, std::uint64_t time);

    enum class Owner { None, Gameplay, Ui, Suppressed };
    struct Press
    {
        Owner owner = Owner::None;
        UiDocumentHandle document = UiDocumentHandle::kInvalid;
    };
    std::array<Press, static_cast<std::size_t>(Input::KeyCode::COUNT)> keys_{};
    std::array<Press, static_cast<std::size_t>(Input::MouseButton::COUNT)> buttons_{};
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
