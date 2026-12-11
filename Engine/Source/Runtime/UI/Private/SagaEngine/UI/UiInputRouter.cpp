// SPDX-License-Identifier: MPL-2.0
/// @file UiInputRouter.cpp
/// @brief Default backend-neutral UI input router implementation.

#include "SagaEngine/UI/IUiInputRouter.h"

#include "SagaEngine/UI/IUiScreenManager.h"

#include <utility>

namespace SagaEngine::UI
{
namespace
{

[[nodiscard]] UiInputDevice DeviceForEvent(UiInputEventType type) noexcept
{
    switch (type)
    {
    case UiInputEventType::MouseMove:
    case UiInputEventType::MouseButton:
    case UiInputEventType::MouseWheel:
        return UiInputDevice::Mouse;
    case UiInputEventType::Key:
        return UiInputDevice::Keyboard;
    case UiInputEventType::Text:
        return UiInputDevice::Text;
    default:
        return UiInputDevice::Unknown;
    }
}

class UiInputRouter final : public IUiInputRouter
{
public:
    explicit UiInputRouter(const IUiScreenManager* screens = nullptr) : screens_(screens) {}

    [[nodiscard]] UiInputRoutingResult RouteInput(
        const UiInputEvent& event) const override
    {
        UiInputRoutingResult result;
        result.device = DeviceForEvent(event.type);
        result.captureState = CaptureState();

        switch (result.device)
        {
        case UiInputDevice::Mouse:
            if (result.captureState.mouseCaptured)
            {
                result.decision =
                    UiInputRoutingDecision::BlockedByMouseCapture;
                result.uiReceivesInput = true;
                result.gameplayBlocked = true;
            }
            break;
        case UiInputDevice::Keyboard:
            if (result.captureState.textInputActive)
            {
                result.decision = UiInputRoutingDecision::BlockedByTextInput;
                result.uiReceivesInput = true;
                result.gameplayBlocked = true;
            }
            else if (result.captureState.keyboardCaptured)
            {
                result.decision =
                    UiInputRoutingDecision::BlockedByKeyboardCapture;
                result.uiReceivesInput = true;
                result.gameplayBlocked = true;
            }
            break;
        case UiInputDevice::Text:
            if (result.captureState.textInputActive)
            {
                result.decision = UiInputRoutingDecision::BlockedByTextInput;
                result.uiReceivesInput = true;
                result.gameplayBlocked = true;
            }
            break;
        default:
            break;
        }

        return result;
    }

    [[nodiscard]] const UiInputCaptureState& CaptureState()
        const noexcept override
    {
        if (screens_ && !screens_->MenuStack().empty())
        {
            modalCapture_.focusedSurface.screenId = screens_->MenuStack().back();
            modalCapture_.focusedSurface.document = screens_->ActiveMenuDocument();
            return modalCapture_;
        }
        return captureState_;
    }

    void SetCaptureState(UiInputCaptureState state) override
    {
        captureState_ = std::move(state);
    }

    void ResetFrameCapture() noexcept override
    {
        captureState_ = {};
    }

private:
    const IUiScreenManager* screens_;
    mutable UiInputCaptureState modalCapture_{true, true, true, {}};
    UiInputCaptureState captureState_;
};

} // namespace

std::unique_ptr<IUiInputRouter> CreateUiInputRouter(const IUiScreenManager& screens)
{
    return std::make_unique<UiInputRouter>(&screens);
}

std::unique_ptr<IUiInputRouter> CreateUiInputRouter()
{
    return std::make_unique<UiInputRouter>();
}

} // namespace SagaEngine::UI
