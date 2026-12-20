#include "platform/SdlPlatform.hpp"
#include "platform/Kit2dSdlBackend.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace movieblast::platform {
namespace {

char translateTextKey(SDL_Keycode key, SDL_Keymod mod) noexcept {
    const bool shift = (mod & SDL_KMOD_SHIFT) != 0;
    if (key >= SDLK_A && key <= SDLK_Z) {
        const char base = static_cast<char>('a' + (key - SDLK_A));
        return shift ? static_cast<char>(std::toupper(static_cast<unsigned char>(base))) : base;
    }
    if (key >= SDLK_0 && key <= SDLK_9) {
        static constexpr char kShifted[10] = { ')', '!', '@', '#', '$', '%', '^', '&', '*', '(' };
        const int idx = static_cast<int>(key - SDLK_0);
        return shift ? kShifted[idx] : static_cast<char>('0' + idx);
    }
    switch (key) {
    case SDLK_SPACE: return ' ';
    case SDLK_MINUS: return shift ? '_' : '-';
    case SDLK_EQUALS: return shift ? '+' : '=';
    case SDLK_LEFTBRACKET: return shift ? '{' : '[';
    case SDLK_RIGHTBRACKET: return shift ? '}' : ']';
    case SDLK_BACKSLASH: return shift ? '|' : '\\';
    case SDLK_SEMICOLON: return shift ? ':' : ';';
    case SDLK_APOSTROPHE: return shift ? '"' : '\'';
    case SDLK_GRAVE: return shift ? '~' : '`';
    case SDLK_COMMA: return shift ? '<' : ',';
    case SDLK_PERIOD: return shift ? '>' : '.';
    case SDLK_SLASH: return shift ? '?' : '/';
    default: return '\0';
    }
}

UiCommand commandForKey(SDL_Keycode key) noexcept {
    switch (key) {
    case SDLK_UP: return UiCommand::Up;
    case SDLK_DOWN: return UiCommand::Down;
    case SDLK_LEFT: return UiCommand::Left;
    case SDLK_RIGHT: return UiCommand::Right;
    case SDLK_RETURN:
    case SDLK_KP_ENTER:
    case SDLK_SELECT:
    case SDLK_SPACE:
        return UiCommand::Confirm;
    case SDLK_ESCAPE:
    case SDLK_BACKSPACE:
    case SDLK_AC_BACK:
        return UiCommand::Back;
    case SDLK_S:
        return UiCommand::Subtitles;
    case SDLK_A:
        return UiCommand::Audio;
    case SDLK_E:
        return UiCommand::CycleEncoding;
    case SDLK_F:
        return UiCommand::ToggleFullscreen;
    case SDLK_EQUALS:
    case SDLK_PLUS:
        return UiCommand::VolumeUp;
    case SDLK_MINUS:
        return UiCommand::VolumeDown;
    default:
        return UiCommand::None;
    }
}

} // namespace

SdlPlatform::SdlPlatform() = default;

SdlPlatform::~SdlPlatform() {
    shutdown();
}

bool SdlPlatform::initialize(const PlatformConfig& config, std::string* errorOut) {
    shutdown();

    try {
        kit_ = std::make_unique<kit2d::Kit>(
            kit2d::Flags::INIT_VIDEO |
            kit2d::Flags::INIT_GAMECONTROLLER |
            kit2d::Flags::INIT_EVENTS
        );

        std::uint32_t winFlags = kit2d::Flags::WINDOW_ALLOW_HIGHDPI;
        if (config.hidden) {
            winFlags |= kit2d::Flags::WINDOW_HIDDEN;
        } else if (config.fullscreen) {
            winFlags |= kit2d::Flags::WINDOW_FULLSCREEN_DESKTOP;
            isFullscreen_ = true;
        } else {
            winFlags |= kit2d::Flags::WINDOW_RESIZABLE;
        }

        window_ = std::make_unique<kit2d::Window>(
            config.windowTitle.c_str(),
            kit2d::Flags::WINDOWPOS_CENTERED,
            kit2d::Flags::WINDOWPOS_CENTERED,
            config.width,
            config.height,
            winFlags
        );
    } catch (const std::exception& ex) {
        if (errorOut) *errorOut = ex.what();
        shutdown();
        return false;
    }

    int count = 0;
    if (SDL_JoystickID* ids = SDL_GetJoysticks(&count)) {
        for (int i = 0; i < count; ++i) {
            if (SDL_IsGamepad(ids[i])) {
                if (SDL_Gamepad* pad = SDL_OpenGamepad(ids[i])) {
                    gamepads_[ids[i]] = pad;
                }
            }
        }
        SDL_free(ids);
    }
    return true;
}

void SdlPlatform::shutdown() {
    clearVideoFrame();
    clearThumbnail();
    clearSubtitle();

    for (auto& [id, pad] : gamepads_) {
        if (pad) SDL_CloseGamepad(pad);
    }
    gamepads_.clear();
    stickHorizState_.clear();

    window_.reset();
    kit_.reset();
    isFullscreen_ = false;
}

FrameEvents SdlPlatform::pollEvents(bool textEntryActive) {
    FrameEvents out;
    SDL_Event ev {};

    while (SDL_PollEvent(&ev)) {
        switch (ev.type) {
        case SDL_EVENT_QUIT:
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            out.quitRequested = true;
            break;

        case SDL_EVENT_WINDOW_FOCUS_LOST:
        case SDL_EVENT_WILL_ENTER_BACKGROUND:
            out.focusLost = true;
            break;

        case SDL_EVENT_GAMEPAD_ADDED:
            if (gamepads_.find(ev.gdevice.which) == gamepads_.end()) {
                if (SDL_Gamepad* pad = SDL_OpenGamepad(ev.gdevice.which)) {
                    gamepads_[ev.gdevice.which] = pad;
                }
            }
            break;

        case SDL_EVENT_GAMEPAD_REMOVED:
            if (auto it = gamepads_.find(ev.gdevice.which); it != gamepads_.end()) {
                if (it->second) SDL_CloseGamepad(it->second);
                gamepads_.erase(it);
            }
            stickHorizState_.erase(ev.gdevice.which);
            out.focusLost = true; // Release any held seek if controller disconnected
            break;

        case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        case SDL_EVENT_GAMEPAD_BUTTON_UP: {
            const bool pressed = (ev.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN);
            out.anyActivity = true;
            if (ev.gbutton.button == SDL_GAMEPAD_BUTTON_DPAD_LEFT) {
                out.seekEdges.push_back({ -1, pressed });
                if (pressed) out.commands.push_back(UiCommand::Left);
            } else if (ev.gbutton.button == SDL_GAMEPAD_BUTTON_DPAD_RIGHT) {
                out.seekEdges.push_back({ +1, pressed });
                if (pressed) out.commands.push_back(UiCommand::Right);
            } else if (pressed) {
                switch (ev.gbutton.button) {
                case SDL_GAMEPAD_BUTTON_DPAD_UP: out.commands.push_back(UiCommand::Up); break;
                case SDL_GAMEPAD_BUTTON_DPAD_DOWN: out.commands.push_back(UiCommand::Down); break;
                case SDL_GAMEPAD_BUTTON_SOUTH:
                case SDL_GAMEPAD_BUTTON_START:
                    out.commands.push_back(UiCommand::Confirm);
                    break;
                case SDL_GAMEPAD_BUTTON_EAST:
                    out.commands.push_back(UiCommand::Back);
                    break;
                case SDL_GAMEPAD_BUTTON_NORTH:
                    out.commands.push_back(UiCommand::Subtitles);
                    break;
                case SDL_GAMEPAD_BUTTON_WEST:
                    out.commands.push_back(UiCommand::Audio);
                    break;
                case SDL_GAMEPAD_BUTTON_BACK:
                case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER:
                    out.commands.push_back(UiCommand::CycleEncoding);
                    break;
                default:
                    break;
                }
            }
            break;
        }

        case SDL_EVENT_GAMEPAD_AXIS_MOTION: {
            if (ev.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTX) {
                const float norm = static_cast<float>(ev.gaxis.value) / 32767.0f;
                int& prev = stickHorizState_[ev.gaxis.which];
                int next = prev;
                if (norm <= -0.68f) next = -1;
                else if (norm >= 0.68f) next = +1;
                else if (std::fabs(norm) <= 0.30f) next = 0;

                if (next != prev) {
                    out.anyActivity = true;
                    if (prev != 0) out.seekEdges.push_back({ prev, false });
                    if (next != 0) {
                        out.seekEdges.push_back({ next, true });
                        out.commands.push_back(next < 0 ? UiCommand::Left : UiCommand::Right);
                    }
                    prev = next;
                }
            }
            break;
        }

        case SDL_EVENT_KEY_DOWN: {
            out.anyActivity = true;
            if (textEntryActive) {
                if (ev.key.key == SDLK_BACKSPACE) {
                    out.backspacePressed = true;
                    break;
                }
                if (ev.key.key == SDLK_TAB && !ev.key.repeat) {
                    out.commands.push_back(UiCommand::Down);
                    break;
                }
                if (ev.key.key == SDLK_RETURN || ev.key.key == SDLK_KP_ENTER ||
                    ev.key.key == SDLK_ESCAPE ||
                    ev.key.key == SDLK_UP || ev.key.key == SDLK_DOWN ||
                    ev.key.key == SDLK_LEFT || ev.key.key == SDLK_RIGHT) {
                    if (!ev.key.repeat) {
                        const UiCommand cmd = commandForKey(ev.key.key);
                        if (cmd != UiCommand::None) out.commands.push_back(cmd);
                    }
                    break;
                }
                if ((ev.key.mod & (SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_GUI)) == 0) {
                    const char ch = translateTextKey(ev.key.key, ev.key.mod);
                    if (ch != '\0') out.typedChars.push_back(ch);
                }
                break;
            }

            // CRITICAL: Completely drop OS key-repeat events!
            // Holding Left/Right is driven purely by SeekRepeatGate's live physical held state.
            if (ev.key.repeat) {
                break;
            }

            if (ev.key.key == SDLK_LEFT) {
                out.seekEdges.push_back({ -1, true });
                out.commands.push_back(UiCommand::Left);
            } else if (ev.key.key == SDLK_RIGHT) {
                out.seekEdges.push_back({ +1, true });
                out.commands.push_back(UiCommand::Right);
            } else {
                const UiCommand cmd = commandForKey(ev.key.key);
                if (cmd != UiCommand::None) {
                    out.commands.push_back(cmd);
                }
            }
            break;
        }

        case SDL_EVENT_KEY_UP: {
            if (ev.key.key == SDLK_LEFT) {
                out.seekEdges.push_back({ -1, false });
            } else if (ev.key.key == SDLK_RIGHT) {
                out.seekEdges.push_back({ +1, false });
            }
            break;
        }

        case SDL_EVENT_MOUSE_MOTION:
            out.anyActivity = true;
            break;

        case SDL_EVENT_MOUSE_BUTTON_DOWN:
            if (ev.button.which == SDL_TOUCH_MOUSEID) break;
            out.anyActivity = true;
            if (ev.button.button == SDL_BUTTON_LEFT || ev.button.button == SDL_BUTTON_RIGHT) {
                float rx = ev.button.x;
                float ry = ev.button.y;
                if (SDL_Renderer* r = sdlRenderer()) {
                    SDL_RenderCoordinatesFromWindow(r, ev.button.x, ev.button.y, &rx, &ry);
                }
                out.pointerEvents.push_back({
                    rx,
                    ry,
                    ev.button.button == SDL_BUTTON_LEFT,
                    ev.button.button == SDL_BUTTON_RIGHT,
                    0
                });
            }
            break;

        case SDL_EVENT_FINGER_DOWN:
        case SDL_EVENT_FINGER_MOTION:
        case SDL_EVENT_FINGER_UP:
        case SDL_EVENT_FINGER_CANCELED: {
            out.anyActivity = true;
            const auto outSz = outputSize();
            const float fx = ev.tfinger.x * static_cast<float>(outSz.x > 0 ? outSz.x : 1280);
            const float fy = ev.tfinger.y * static_cast<float>(outSz.y > 0 ? outSz.y : 720);
            if (ev.type == SDL_EVENT_FINGER_DOWN) {
                if (!hasActiveFinger_) {
                    hasActiveFinger_ = true;
                    activeFingerId_ = ev.tfinger.fingerID;
                    out.touchEvents.push_back({ TouchEventPhase::Down, fx, fy });
                }
            } else if (hasActiveFinger_ && ev.tfinger.fingerID == activeFingerId_) {
                if (ev.type == SDL_EVENT_FINGER_MOTION) {
                    out.touchEvents.push_back({ TouchEventPhase::Move, fx, fy });
                } else {
                    const auto phase = (ev.type == SDL_EVENT_FINGER_CANCELED)
                        ? TouchEventPhase::Cancel
                        : TouchEventPhase::Up;
                    hasActiveFinger_ = false;
                    out.touchEvents.push_back({ phase, fx, fy });
                }
            }
            break;
        }

        case SDL_EVENT_MOUSE_WHEEL:
            if (ev.wheel.y != 0.0f) {
                out.anyActivity = true;
                out.pointerEvents.push_back({
                    0.0f, 0.0f, false, false, ev.wheel.y > 0.0f ? 1 : -1
                });
            }
            break;

        default:
            break;
        }
    }

    return out;
}

void SdlPlatform::uploadVideoFrame(const media::VideoFrame& frame) {
    SDL_Renderer* r = sdlRenderer();
    if (!r || !frame.valid()) return;

    if (!videoTexture_ || videoW_ != frame.width || videoH_ != frame.height) {
        clearVideoFrame();
        videoTexture_ = SDL_CreateTexture(
            r,
            SDL_PIXELFORMAT_RGBA32,
            SDL_TEXTUREACCESS_STREAMING,
            static_cast<int>(frame.width),
            static_cast<int>(frame.height)
        );
        if (!videoTexture_) return;
        SDL_SetTextureScaleMode(videoTexture_, SDL_SCALEMODE_LINEAR);
        videoW_ = frame.width;
        videoH_ = frame.height;
    }

    SDL_UpdateTexture(
        videoTexture_,
        nullptr,
        frame.rgbaPixels.data(),
        static_cast<int>(frame.width * 4)
    );
}

void SdlPlatform::renderVideoFrame(int dstX, int dstY, int dstW, int dstH) {
    SDL_Renderer* r = sdlRenderer();
    if (!r || !videoTexture_) return;
    const SDL_FRect dst {
        static_cast<float>(dstX),
        static_cast<float>(dstY),
        static_cast<float>(dstW),
        static_cast<float>(dstH)
    };
    SDL_RenderTexture(r, videoTexture_, nullptr, &dst);
}

void SdlPlatform::clearVideoFrame() {
    if (videoTexture_) {
        SDL_DestroyTexture(videoTexture_);
        videoTexture_ = nullptr;
    }
    videoW_ = 0;
    videoH_ = 0;
}

void SdlPlatform::uploadThumbnail(const media::ThumbnailImage& thumb) {
    SDL_Renderer* r = sdlRenderer();
    if (!r || !thumb.valid()) return;

    if (!thumbTexture_ || thumbW_ != thumb.width || thumbH_ != thumb.height) {
        clearThumbnail();
        thumbTexture_ = SDL_CreateTexture(
            r,
            SDL_PIXELFORMAT_RGBA32,
            SDL_TEXTUREACCESS_STREAMING,
            thumb.width,
            thumb.height
        );
        if (!thumbTexture_) return;
        SDL_SetTextureScaleMode(thumbTexture_, SDL_SCALEMODE_LINEAR);
        thumbW_ = thumb.width;
        thumbH_ = thumb.height;
    }

    SDL_UpdateTexture(thumbTexture_, nullptr, thumb.rgbaPixels.data(), thumb.width * 4);
    uploadedThumbSeg_ = thumb.segmentIndex;
}

void SdlPlatform::renderThumbnail(int dstX, int dstY, int dstW, int dstH) {
    SDL_Renderer* r = sdlRenderer();
    if (!r || !thumbTexture_) return;
    const SDL_FRect dst {
        static_cast<float>(dstX),
        static_cast<float>(dstY),
        static_cast<float>(dstW),
        static_cast<float>(dstH)
    };
    SDL_RenderTexture(r, thumbTexture_, nullptr, &dst);
}

void SdlPlatform::clearThumbnail() {
    if (thumbTexture_) {
        SDL_DestroyTexture(thumbTexture_);
        thumbTexture_ = nullptr;
    }
    thumbW_ = 0;
    thumbH_ = 0;
    uploadedThumbSeg_ = -1;
}

void SdlPlatform::uploadSubtitle(const subtitles::RenderedSubtitleBitmap& bitmap) {
    SDL_Renderer* r = sdlRenderer();
    if (!r || bitmap.empty()) {
        clearSubtitle();
        return;
    }

    if (!subtitleTexture_ || subtitleW_ != bitmap.width || subtitleH_ != bitmap.height) {
        clearSubtitle();
        subtitleTexture_ = SDL_CreateTexture(
            r,
            SDL_PIXELFORMAT_RGBA32,
            SDL_TEXTUREACCESS_STREAMING,
            bitmap.width,
            bitmap.height
        );
        if (!subtitleTexture_) return;
        SDL_SetTextureBlendMode(subtitleTexture_, SDL_BLENDMODE_BLEND);
        SDL_SetTextureScaleMode(subtitleTexture_, SDL_SCALEMODE_LINEAR);
        subtitleW_ = bitmap.width;
        subtitleH_ = bitmap.height;
    }

    SDL_UpdateTexture(subtitleTexture_, nullptr, bitmap.rgbaPixels.data(), bitmap.width * 4);
}

void SdlPlatform::renderSubtitle(int centerX, int bottomY) {
    SDL_Renderer* r = sdlRenderer();
    if (!r || !subtitleTexture_ || subtitleW_ <= 0 || subtitleH_ <= 0) return;
    const SDL_FRect dst {
        static_cast<float>(centerX - subtitleW_ / 2),
        static_cast<float>(bottomY - subtitleH_),
        static_cast<float>(subtitleW_),
        static_cast<float>(subtitleH_)
    };
    SDL_RenderTexture(r, subtitleTexture_, nullptr, &dst);
}

void SdlPlatform::clearSubtitle() {
    if (subtitleTexture_) {
        SDL_DestroyTexture(subtitleTexture_);
        subtitleTexture_ = nullptr;
    }
    subtitleW_ = 0;
    subtitleH_ = 0;
}

void SdlPlatform::toggleFullscreen() {
    if (SDL_Window* w = sdlWindow()) {
        isFullscreen_ = !isFullscreen_;
        SDL_SetWindowFullscreen(w, isFullscreen_);
    }
}

kit2d::Point SdlPlatform::outputSize() const {
    if (!Kit2dSdlBridge::activeRenderer()) return { 1280, 720 };
    return graphics_.getOutputSize();
}

SDL_Renderer* SdlPlatform::sdlRenderer() const noexcept {
    return Kit2dSdlBridge::activeRenderer();
}

SDL_Window* SdlPlatform::sdlWindow() const noexcept {
    return Kit2dSdlBridge::activeWindow();
}

} // namespace movieblast::platform
