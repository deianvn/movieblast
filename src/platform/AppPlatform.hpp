#pragma once

#include "core/LaunchHandoff.hpp"
#include "core/RemoteSeekMode.hpp"
#include "media/MediaEngine.hpp"
#include "media/ThumbnailService.hpp"
#include "subtitles/SubtitleRenderer.hpp"

#include <kit2d/core.hpp>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace movieblast::platform {

using TouchEventPhase = kit2d::TouchPhase;
using PointerEvent = kit2d::PointerEvent;
using PlatformConfig = kit2d::WindowConfig;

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

struct FrameEvents {
    kit2d::EventFrame input;
    kit2d::TextInput text;
    bool focusLost {};
    bool anyActivity {};
    std::vector<UiCommand> commands;
    std::vector<SeekDirectionEdge> seekEdges;
};

// Decode the Android UI thread's coalesced state. Also used by input regression tests.
void appendRemoteDirectionEvents(FrameEvents& events, int& activeDirection, std::uint32_t snapshot,
                                 core::RemoteSeekMode mode = core::RemoteSeekMode::Auto);

class AppPlatform {
public:
    AppPlatform();
    ~AppPlatform();

    AppPlatform(const AppPlatform&) = delete;
    AppPlatform& operator=(const AppPlatform&) = delete;

    bool initialize(const PlatformConfig& config, std::string* errorOut = nullptr);
    void shutdown();

    FrameEvents pollEvents(bool textEntryActive = false, bool simulateTouchWithMouse = false);
    void setRemoteSeekMode(core::RemoteSeekMode mode) noexcept { remoteSeekMode_ = mode; }

    // GPU textures for streaming video, 10s preview thumbnail, and rendered Unicode subtitles.
    void uploadVideoFrame(const media::VideoFrame& frame);
    void renderVideoFrame(int dstX, int dstY, int dstW, int dstH);
    bool hasVideoFrame() const noexcept { return static_cast<bool>(videoTexture_); }
    int videoWidth() const noexcept { return videoTexture_.getSize().x; }
    int videoHeight() const noexcept { return videoTexture_.getSize().y; }
    void clearVideoFrame();

    void uploadThumbnail(const media::ThumbnailImage& thumb);
    void renderThumbnail(int dstX, int dstY, int dstW, int dstH);
    int uploadedThumbnailSegment() const noexcept { return uploadedThumbSeg_; }
    void clearThumbnail();

    void uploadSubtitle(const subtitles::RenderedSubtitleBitmap& bitmap, float pixelScale = 1.0f);
    void renderSubtitle(int centerX, int bottomY);
    bool hasSubtitle() const noexcept { return static_cast<bool>(subtitleTexture_) && subtitleActiveWidth_ > 0 && subtitleActiveHeight_ > 0; }
    void clearSubtitle();

    void toggleFullscreen();
    std::optional<core::LaunchHandoffRequest> pollPendingHandoff() const;
    kit2d::Point windowSize() const;
    kit2d::Point physicalOutputSize() const { return graphics_.getPhysicalOutputSize(); }
    kit2d::Graphics& graphics() noexcept { return graphics_; }
private:
    void pollRemoteDirections(FrameEvents& frame);
    std::unique_ptr<kit2d::Kit> kit_;
    std::unique_ptr<kit2d::Window> window_;
    kit2d::Graphics graphics_;
    bool isFullscreen_ { false };

    kit2d::Texture videoTexture_;
    kit2d::Texture thumbTexture_;
    kit2d::Texture subtitleTexture_;
    int subtitleActiveWidth_ { 0 };
    int subtitleActiveHeight_ { 0 };
    int uploadedThumbSeg_ { -1 };
    float subtitlePixelScale_ { 1.0f };

    std::unordered_map<kit2d::DeviceId, int> stickHorizState_;
    int remoteActiveDirection_ { 0 };
    core::RemoteSeekMode remoteSeekMode_ { core::RemoteSeekMode::Cec };
};

} // namespace movieblast::platform
