#pragma once

#include "core/LaunchHandoff.hpp"
#include "core/RemoteSeekMode.hpp"
#include "media/MediaEngine.hpp"
#include "media/ThumbnailService.hpp"
#include "subtitles/SubtitleRenderer.hpp"

#include <SDL3/SDL.h>
#include <kit2d/core.hpp>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace movieblast::platform {

enum class DeviceFormFactor : std::uint8_t {
    Auto = 0, // Desktop / unknown: adapts dynamically to window aspect & touch
    Tv,       // Apple TV, Android TV, or forced TV mode
    Phone,    // iOS / Android phone, or forced Phone mode
};

DeviceFormFactor detectPlatformFormFactor() noexcept;

enum class UiCommand : std::uint8_t {
    None = 0,
    Up,
    Down,
    Left,
    Right,
    Confirm,
    Back,
    Subtitles,
    Audio,
    CycleEncoding,
    ToggleFullscreen,
    VolumeUp,
    VolumeDown,
};

// Physical press/release transition for horizontal seeking (OS repeat events are DROPPED).
struct SeekDirectionEdge {
    int direction { 0 }; // -1 = Left, +1 = Right
    bool pressed { false };
    bool discrete { false }; // CEC compatibility: one step per distinct press, no hold timer.
};

struct PointerEvent {
    float x { 0.0f };
    float y { 0.0f };
    bool leftClick { false };
    bool rightClick { false };
    int scrollY { 0 };
};

enum class TouchEventPhase : std::uint8_t {
    Down = 0,
    Move,
    Up,
    Cancel,
};

struct TouchEvent {
    TouchEventPhase phase { TouchEventPhase::Down };
    float x { 0.0f };
    float y { 0.0f };
};

struct FrameEvents {
    bool quitRequested { false };
    bool focusLost { false };
    bool enteredBackground { false };
    bool enteredForeground { false };
    bool renderReset { false };
    bool anyActivity { false };
    int verticalNavigation { 0 };
    std::vector<UiCommand> commands;
    std::vector<SeekDirectionEdge> seekEdges;
    std::vector<char> typedChars;
    bool backspacePressed { false };
    std::vector<PointerEvent> pointerEvents;
    std::vector<TouchEvent> touchEvents;
};

struct PlatformConfig {
    std::string windowTitle { "MovieBlast" };
    int width { 1280 };
    int height { 720 };
    bool fullscreen { false };
    bool hidden { false };
};

// Decode the Android UI thread's coalesced state. Also used by input regression tests.
void appendRemoteDirectionEvents(FrameEvents& events, int& activeDirection, std::uint32_t snapshot,
                                 core::RemoteSeekMode mode = core::RemoteSeekMode::Auto);

class SdlPlatform {
public:
    SdlPlatform();
    ~SdlPlatform();

    SdlPlatform(const SdlPlatform&) = delete;
    SdlPlatform& operator=(const SdlPlatform&) = delete;

    bool initialize(const PlatformConfig& config, std::string* errorOut = nullptr);
    void shutdown();

    FrameEvents pollEvents(bool textEntryActive = false, bool simulateTouchWithMouse = false);
    void setRemoteSeekMode(core::RemoteSeekMode mode) noexcept { remoteSeekMode_ = mode; }

    // GPU textures for streaming video, 10s preview thumbnail, and rendered Unicode subtitles.
    void uploadVideoFrame(const media::VideoFrame& frame);
    void renderVideoFrame(int dstX, int dstY, int dstW, int dstH);
    bool hasVideoFrame() const noexcept { return videoTexture_ != nullptr; }
    int videoWidth() const noexcept { return static_cast<int>(videoW_); }
    int videoHeight() const noexcept { return static_cast<int>(videoH_); }
    void clearVideoFrame();

    void uploadThumbnail(const media::ThumbnailImage& thumb);
    void renderThumbnail(int dstX, int dstY, int dstW, int dstH);
    int uploadedThumbnailSegment() const noexcept { return uploadedThumbSeg_; }
    void clearThumbnail();

    void uploadSubtitle(const subtitles::RenderedSubtitleBitmap& bitmap, float pixelScale = 1.0f);
    void renderSubtitle(int centerX, int bottomY);
    bool hasSubtitle() const noexcept { return subtitleTexture_ != nullptr; }
    void clearSubtitle();

    void toggleFullscreen();
    std::optional<core::LaunchHandoffRequest> pollPendingHandoff() const;
    kit2d::Point windowSize() const;
    kit2d::Point outputSize() const;
    kit2d::Point physicalOutputSize() const;
    kit2d::Graphics& graphics() noexcept { return graphics_; }
    SDL_Renderer* sdlRenderer() const noexcept;
    SDL_Window* sdlWindow() const noexcept;

private:
    std::unique_ptr<kit2d::Kit> kit_;
    std::unique_ptr<kit2d::Window> window_;
    kit2d::Graphics graphics_;
    bool isFullscreen_ { false };

    SDL_Texture* videoTexture_ { nullptr };
    std::uint32_t videoW_ { 0 };
    std::uint32_t videoH_ { 0 };

    SDL_Texture* thumbTexture_ { nullptr };
    int thumbW_ { 0 };
    int thumbH_ { 0 };
    int uploadedThumbSeg_ { -1 };

    SDL_Texture* subtitleTexture_ { nullptr };
    int subtitleW_ { 0 };
    int subtitleH_ { 0 };
    float subtitlePixelScale_ { 1.0f };

    std::unordered_map<SDL_JoystickID, SDL_Gamepad*> gamepads_;
    std::unordered_map<SDL_JoystickID, int> stickHorizState_;
    bool hasActiveFinger_ { false };
    SDL_FingerID activeFingerId_ { 0 };
    bool mouseTouchHeld_ { false };
    int remoteActiveDirection_ { 0 };
    core::RemoteSeekMode remoteSeekMode_ { core::RemoteSeekMode::Cec };
};

} // namespace movieblast::platform
