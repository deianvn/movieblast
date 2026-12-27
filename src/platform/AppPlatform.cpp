#include "platform/AppPlatform.hpp"

#include <kit2d/core/System.hpp>
#include <cmath>

namespace movieblast::platform {
namespace {

UiCommand commandForKey(kit2d::Key key) {
    using Key = kit2d::Key;
    switch (key) {
    case Key::Up: return UiCommand::Up;
    case Key::Down: return UiCommand::Down;
    case Key::Left: return UiCommand::Left;
    case Key::Right: return UiCommand::Right;
    case Key::Enter: case Key::KeypadEnter: case Key::Select: case Key::Space:
        return UiCommand::Confirm;
    case Key::Escape: case Key::Backspace: case Key::Back: return UiCommand::Back;
    case Key::S: return UiCommand::Subtitles;
    case Key::A: return UiCommand::Audio;
    case Key::E: return UiCommand::CycleEncoding;
    case Key::F: return UiCommand::ToggleFullscreen;
    case Key::Equals: case Key::Plus: return UiCommand::VolumeUp;
    case Key::Minus: return UiCommand::VolumeDown;
    default: return UiCommand::None;
    }
}

UiCommand commandForButton(kit2d::ControllerButton button) {
    using Button = kit2d::ControllerButton;
    switch (button) {
    case Button::DPadUp: return UiCommand::Up;
    case Button::DPadDown: return UiCommand::Down;
    case Button::DPadLeft: return UiCommand::Left;
    case Button::DPadRight: return UiCommand::Right;
    case Button::A: case Button::Start: return UiCommand::Confirm;
    case Button::B: return UiCommand::Back;
    case Button::Y: return UiCommand::Subtitles;
    case Button::X: return UiCommand::Audio;
    case Button::Back: case Button::LeftShoulder: return UiCommand::CycleEncoding;
    default: return UiCommand::None;
    }
}

void appendCommand(FrameEvents& frame, UiCommand command, bool pressed, bool seeking) {
    if (command == UiCommand::None) return;
    if (pressed) frame.commands.push_back(command);
    if (seeking && (command == UiCommand::Left || command == UiCommand::Right))
        frame.seekEdges.push_back({command == UiCommand::Left ? -1 : 1, pressed});
}

void updateHorizontalStick(FrameEvents& frame, int& current, float value) {
    int direction = current;
    if (value <= -0.68f) direction = -1;
    else if (value >= 0.68f) direction = 1;
    else if (std::fabs(value) <= 0.30f) direction = 0;
    if (current == direction) return;
    frame.anyActivity = true;
    if (current) frame.seekEdges.push_back({current, false});
    if (direction) appendCommand(frame, direction < 0 ? UiCommand::Left : UiCommand::Right, true, true);
    current = direction;
}

} // namespace

AppPlatform::AppPlatform() = default;
AppPlatform::~AppPlatform() = default;

bool AppPlatform::initialize(const PlatformConfig& config, std::string* errorOut) {
    shutdown();
    try {
        kit_ = std::make_unique<kit2d::Kit>(kit2d::Flags::INIT_VIDEO | kit2d::Flags::INIT_GAMECONTROLLER |
                                            kit2d::Flags::INIT_EVENTS);
        auto windowConfig = config;
#if defined(__ANDROID__)
        windowConfig.transparent = true;
#endif
        window_ = std::make_unique<kit2d::Window>(windowConfig);
        isFullscreen_ = config.fullscreen && !config.hidden;
        return true;
    } catch (const std::exception& error) {
        if (errorOut) *errorOut = error.what();
        shutdown();
        return false;
    }
}

void AppPlatform::shutdown() {
    clearVideoFrame();
    clearThumbnail();
    clearSubtitle();
    subtitleTexture_ = {};
    stickHorizState_.clear();
    remoteActiveDirection_ = 0;
    window_.reset();
    kit_.reset();
}

FrameEvents AppPlatform::pollEvents(bool textEntryActive, bool simulateTouchWithMouse) {
    if (window_) {
        window_->setTextInputActive(textEntryActive && kit2d::usesSystemTextKeyboard());
    }
    FrameEvents frame;
    frame.input = window_->pollEvents(simulateTouchWithMouse ? kit2d::MouseMode::EmulateTouch : kit2d::MouseMode::Pointer);
    frame.anyActivity = !frame.input.pointerEvents.empty();
    bool hasSystemTextInput = false;
    for (const auto& event : frame.input.controls) {
        if (std::holds_alternative<kit2d::TextInputEvent>(event)) {
            hasSystemTextInput = true;
            break;
        }
    }
    for (const auto& event : frame.input.controls) {
        if (const auto* textEv = std::get_if<kit2d::TextInputEvent>(&event)) {
            frame.anyActivity = true;
            if (textEntryActive) frame.text.appendUtf8(textEv->text);
        } else if (const auto* key = std::get_if<kit2d::KeyEvent>(&event)) {
            frame.anyActivity |= key->pressed;
            kit2d::TextInput keyText;
            const auto code = key->pressed ? keyText.commandKey(*key, textEntryActive) : key->key;
            frame.text.backspacePressed |= keyText.backspacePressed;
            if (!hasSystemTextInput) {
                frame.text.typedChars.insert(frame.text.typedChars.end(), keyText.typedChars.begin(), keyText.typedChars.end());
            }
            appendCommand(frame, commandForKey(code), key->pressed, !textEntryActive || !key->pressed);
        } else if (const auto* button = std::get_if<kit2d::ButtonEvent>(&event)) {
            frame.anyActivity = true;
            appendCommand(frame, commandForButton(button->button), button->pressed, true);
        } else if (const auto* axis = std::get_if<kit2d::AxisEvent>(&event)) {
            if (axis->axis == kit2d::ControllerAxis::LeftX)
                updateHorizontalStick(frame, stickHorizState_[axis->id], axis->value);
        } else if (const auto* removed = std::get_if<kit2d::DeviceRemoved>(&event)) {
            stickHorizState_.erase(removed->id);
            frame.focusLost = true;
        } else if (const auto* window = std::get_if<kit2d::WindowEvent>(&event)) {
            frame.focusLost |= *window == kit2d::WindowEvent::FocusLost;
        }
    }
    if (frame.focusLost) stickHorizState_.clear();
    pollRemoteDirections(frame);
    if (core::usesCecSeeking(remoteSeekMode_))
        for (auto& edge : frame.seekEdges) edge.discrete = true;
    return frame;
}

kit2d::Point AppPlatform::windowSize() const {
    const auto bounds = window_->getBounds();
    return {bounds.width, bounds.height};
}

void AppPlatform::toggleFullscreen() {
    window_->setFullscreen(!isFullscreen_);
    isFullscreen_ = !isFullscreen_;
}

} // namespace movieblast::platform
