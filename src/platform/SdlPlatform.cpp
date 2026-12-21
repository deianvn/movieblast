#include "platform/SdlPlatform.hpp"
#include "platform/Kit2dSdlBackend.hpp"

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif
#if defined(__ANDROID__)
#include <SDL3/SDL_system.h>
#include <jni.h>
#endif

#include <algorithm>
#include <cctype>
#include <cmath>
#include <utility>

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

DeviceFormFactor detectPlatformFormFactor() noexcept {
#if defined(__APPLE__) && defined(TARGET_OS_TV) && TARGET_OS_TV
    return DeviceFormFactor::Tv;
#elif defined(__APPLE__) && defined(TARGET_OS_IOS) && TARGET_OS_IOS
    return DeviceFormFactor::Phone;
#elif defined(__ANDROID__)
    return SDL_IsTV() ? DeviceFormFactor::Tv : DeviceFormFactor::Phone;
#else
    return DeviceFormFactor::Auto;
#endif
}

void appendRemoteDirectionEvents(FrameEvents& events, int& activeDirection, std::uint32_t snapshot,
                                 core::RemoteSeekMode mode) {
    const unsigned held = snapshot & 3u;
    const unsigned taps = (snapshot >> 2u) & 3u;
    const unsigned last = (snapshot >> 4u) & 3u;
    const bool discrete = core::usesCecSeeking(mode);
    if (discrete) {
        // A CEC repeat may have a fresh timestamp. Only the initial press is an action;
        // held state is never allowed to drive the player's repeat timer in this mode.
        if (activeDirection != 0) events.seekEdges.push_back({ activeDirection, false });
        activeDirection = 0;
        if (taps != 0) {
            const unsigned tap = (taps & last) != 0 ? last : (taps & 2u) != 0 ? 2u : 1u;
            const int direction = tap == 1u ? -1 : 1;
            events.seekEdges.push_back({ direction, true, true });
            events.seekEdges.push_back({ direction, false, true });
            events.commands.push_back(direction < 0 ? UiCommand::Left : UiCommand::Right);
            events.anyActivity = true;
        }
        return;
    }
    const int desired = (held & last) != 0 ? (last == 1u ? -1 : 1)
        : held == 1u ? -1 : held == 2u ? 1 : 0;
    if (desired != 0 && activeDirection == desired &&
        (taps & (desired < 0 ? 1u : 2u)) != 0) {
        // UP followed by a new DOWN can both arrive between native frames.
        // The current held bit alone would swallow that new click.
        events.seekEdges.push_back({ activeDirection, false });
        activeDirection = 0;
    }
    if (activeDirection != desired) {
        if (activeDirection != 0) events.seekEdges.push_back({ activeDirection, false });
        activeDirection = desired;
        if (desired != 0) {
            events.seekEdges.push_back({ desired, true });
            events.commands.push_back(desired < 0 ? UiCommand::Left : UiCommand::Right);
        }
        events.anyActivity = true;
    }
    if (desired == 0 && taps != 0) {
        const unsigned tap = (taps & last) != 0 ? last : (taps & 2u) != 0 ? 2u : 1u;
        const int direction = tap == 1u ? -1 : 1;
        events.seekEdges.push_back({ direction, true });
        events.seekEdges.push_back({ direction, false });
        events.commands.push_back(direction < 0 ? UiCommand::Left : UiCommand::Right);
        events.anyActivity = true;
    }
}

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
    hasActiveFinger_ = false;
    mouseTouchHeld_ = false;

    window_.reset();
    remoteActiveDirection_ = 0;
    kit_.reset();
    isFullscreen_ = false;
}

FrameEvents SdlPlatform::pollEvents(bool textEntryActive, bool simulateTouchWithMouse) {
    FrameEvents out;
    SDL_Event ev {};

    auto toRenderCoords = [&](float wx, float wy) -> std::pair<float, float> {
        float rx = wx;
        float ry = wy;
        if (SDL_Renderer* r = sdlRenderer()) {
            SDL_RenderCoordinatesFromWindow(r, wx, wy, &rx, &ry);
        }
        return { rx, ry };
    };

    while (SDL_PollEvent(&ev)) {
        switch (ev.type) {
        case SDL_EVENT_QUIT:
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            out.quitRequested = true;
            break;

        case SDL_EVENT_WINDOW_FOCUS_LOST:
            if (hasActiveFinger_ || mouseTouchHeld_) {
                hasActiveFinger_ = false;
                mouseTouchHeld_ = false;
                out.touchEvents.push_back({ TouchEventPhase::Cancel, 0.0f, 0.0f });
            }
            out.focusLost = true;
            break;

        case SDL_EVENT_WILL_ENTER_BACKGROUND:
        case SDL_EVENT_DID_ENTER_BACKGROUND:
            if (hasActiveFinger_ || mouseTouchHeld_) {
                hasActiveFinger_ = false;
                mouseTouchHeld_ = false;
                out.touchEvents.push_back({ TouchEventPhase::Cancel, 0.0f, 0.0f });
            }
            out.focusLost = true;
            out.enteredBackground = true;
            break;

        case SDL_EVENT_WILL_ENTER_FOREGROUND:
        case SDL_EVENT_DID_ENTER_FOREGROUND:
        case SDL_EVENT_WINDOW_RESTORED:
        case SDL_EVENT_WINDOW_FOCUS_GAINED:
            hasActiveFinger_ = false;
            mouseTouchHeld_ = false;
            out.enteredForeground = true;
            break;

        case SDL_EVENT_RENDER_TARGETS_RESET:
        case SDL_EVENT_RENDER_DEVICE_RESET:
            out.renderReset = true;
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
                // Android TV remotes send OK/DPAD_CENTER as SDLK_SELECT and Back as SDLK_AC_BACK;
                // they must reach the UI while a text field is focused so OK opens the on-screen keyboard.
                if (ev.key.key == SDLK_RETURN || ev.key.key == SDLK_KP_ENTER ||
                    ev.key.key == SDLK_SELECT || ev.key.key == SDLK_AC_BACK ||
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
            if (ev.motion.which == SDL_TOUCH_MOUSEID) break;
            out.anyActivity = true;
            if (simulateTouchWithMouse && mouseTouchHeld_) {
                const auto [rx, ry] = toRenderCoords(ev.motion.x, ev.motion.y);
                out.touchEvents.push_back({ TouchEventPhase::Move, rx, ry });
            }
            break;

        case SDL_EVENT_MOUSE_BUTTON_DOWN:
            if (ev.button.which == SDL_TOUCH_MOUSEID) break;
            out.anyActivity = true;
            if (simulateTouchWithMouse && ev.button.button == SDL_BUTTON_LEFT) {
                mouseTouchHeld_ = true;
                const auto [rx, ry] = toRenderCoords(ev.button.x, ev.button.y);
                out.touchEvents.push_back({ TouchEventPhase::Down, rx, ry });
            } else if (ev.button.button == SDL_BUTTON_LEFT || ev.button.button == SDL_BUTTON_RIGHT) {
                const auto [rx, ry] = toRenderCoords(ev.button.x, ev.button.y);
                out.pointerEvents.push_back({
                    rx,
                    ry,
                    ev.button.button == SDL_BUTTON_LEFT,
                    ev.button.button == SDL_BUTTON_RIGHT,
                    0
                });
            }
            break;

        case SDL_EVENT_MOUSE_BUTTON_UP:
            if (ev.button.which == SDL_TOUCH_MOUSEID) break;
            if (mouseTouchHeld_ && ev.button.button == SDL_BUTTON_LEFT) {
                mouseTouchHeld_ = false;
                const auto [rx, ry] = toRenderCoords(ev.button.x, ev.button.y);
                out.touchEvents.push_back({ TouchEventPhase::Up, rx, ry });
            }
            break;

        case SDL_EVENT_FINGER_DOWN:
        case SDL_EVENT_FINGER_MOTION:
        case SDL_EVENT_FINGER_UP:
        case SDL_EVENT_FINGER_CANCELED: {
            out.anyActivity = true;
            const auto winSz = windowSize();
            const float wx = ev.tfinger.x * static_cast<float>(winSz.x > 0 ? winSz.x : 480);
            const float wy = ev.tfinger.y * static_cast<float>(winSz.y > 0 ? winSz.y : 860);
            const auto [fx, fy] = toRenderCoords(wx, wy);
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

#if defined(__ANDROID__)
    // Java observes release immediately, before SDL drains queued native key events.
    auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    auto activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (env && activity) {
        const jclass cls = env->GetObjectClass(activity);
        const jmethodID method = cls ? env->GetMethodID(cls, "consumeRemoteDirections", "(I)J") : nullptr;
        if (method) {
            const auto snapshot = static_cast<std::uint32_t>(
                env->CallLongMethod(activity, method, static_cast<jint>(remoteSeekMode_)));
            if (!env->ExceptionCheck()) {
                appendRemoteDirectionEvents(out, remoteActiveDirection_, snapshot, remoteSeekMode_);
            }
        }
        if (env->ExceptionCheck()) env->ExceptionClear();
        if (cls) env->DeleteLocalRef(cls);
        env->DeleteLocalRef(activity);
    }
#endif
    if (core::usesCecSeeking(remoteSeekMode_)) {
        // Explicit CEC mode also covers keyboard/gamepad paths that bypass Java key events.
        for (auto& edge : out.seekEdges) edge.discrete = true;
    }
    if (SDL_Window* window = sdlWindow(); window && (SDL_GetWindowFlags(window) & SDL_WINDOW_INPUT_FOCUS)) {
        const auto* keyboard = SDL_GetKeyboardState(nullptr);
        bool up = keyboard[SDL_SCANCODE_UP], down = keyboard[SDL_SCANCODE_DOWN];
        for (const auto& [id, pad] : gamepads_) {
            (void)id;
            up |= SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_UP) ||
                SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY) < -18000;
            down |= SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_DOWN) ||
                SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY) > 18000;
        }
        out.verticalNavigation = up == down ? 0 : up ? -1 : 1;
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

void SdlPlatform::uploadSubtitle(const subtitles::RenderedSubtitleBitmap& bitmap, float pixelScale) {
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
    subtitlePixelScale_ = std::max(0.1f, pixelScale);
}

void SdlPlatform::renderSubtitle(int centerX, int bottomY) {
    SDL_Renderer* r = sdlRenderer();
    if (!r || !subtitleTexture_ || subtitleW_ <= 0 || subtitleH_ <= 0) return;
    const float width = static_cast<float>(subtitleW_) / subtitlePixelScale_;
    const float height = static_cast<float>(subtitleH_) / subtitlePixelScale_;
    const SDL_FRect dst {
        static_cast<float>(centerX) - width * 0.5f,
        static_cast<float>(bottomY) - height,
        width,
        height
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

std::optional<core::LaunchHandoffRequest> SdlPlatform::pollPendingHandoff() const {
#if defined(__ANDROID__)
    auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    auto activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (!env || !activity) {
        return std::nullopt;
    }

    jclass cls = env->GetObjectClass(activity);
    if (!cls) {
        env->DeleteLocalRef(activity);
        return std::nullopt;
    }

    jmethodID mid = env->GetMethodID(cls, "consumePendingHandoff", "()[Ljava/lang/String;");
    if (!mid) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        env->DeleteLocalRef(cls);
        env->DeleteLocalRef(activity);
        return std::nullopt;
    }

    auto arr = static_cast<jobjectArray>(env->CallObjectMethod(activity, mid));
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        arr = nullptr;
    }

    std::optional<core::LaunchHandoffRequest> result;
    if (arr) {
        const jsize len = env->GetArrayLength(arr);
        auto getElem = [&](jsize idx) -> std::string {
            if (idx >= len) return {};
            auto jstr = static_cast<jstring>(env->GetObjectArrayElement(arr, idx));
            if (!jstr) return {};
            const char* chars = env->GetStringUTFChars(jstr, nullptr);
            std::string out = chars ? chars : "";
            if (chars) env->ReleaseStringUTFChars(jstr, chars);
            env->DeleteLocalRef(jstr);
            return out;
        };

        if (len >= 9) {
            core::LaunchHandoffRequest req;
            req.mediaUri = getElem(0);
            req.fallbackStreamUrl = getElem(1);
            req.displayTitle = getElem(2);
            req.filenameEncoding = getElem(3);
            req.credUsername = getElem(4);
            req.credPassword = getElem(5);
            req.credDomain = getElem(6);
            req.hasCredentials = (getElem(7) == "1");
            req.saveCredentials = (getElem(8) == "1");
            if (len >= 10) {
                req.subtitleUri = getElem(9);
            }
            if (req.valid()) {
                result = std::move(req);
            }
        }
        env->DeleteLocalRef(arr);
    }

    env->DeleteLocalRef(cls);
    env->DeleteLocalRef(activity);
    return result;
#else
    return std::nullopt;
#endif
}

kit2d::Point SdlPlatform::windowSize() const {
    if (SDL_Window* win = sdlWindow()) {
        int w = 0;
        int h = 0;
        if (SDL_GetWindowSize(win, &w, &h) && w > 0 && h > 0) {
            return { w, h };
        }
    }
    return outputSize();
}

kit2d::Point SdlPlatform::outputSize() const {
    if (!Kit2dSdlBridge::activeRenderer()) return { 1280, 720 };
    return graphics_.getOutputSize();
}

kit2d::Point SdlPlatform::physicalOutputSize() const {
    int width = 0, height = 0;
    if (auto* renderer = sdlRenderer(); renderer &&
        SDL_GetRenderOutputSize(renderer, &width, &height) && width > 0 && height > 0)
        return { width, height };
    return outputSize();
}

SDL_Renderer* SdlPlatform::sdlRenderer() const noexcept {
    return Kit2dSdlBridge::activeRenderer();
}

SDL_Window* SdlPlatform::sdlWindow() const noexcept {
    return Kit2dSdlBridge::activeWindow();
}

} // namespace movieblast::platform
