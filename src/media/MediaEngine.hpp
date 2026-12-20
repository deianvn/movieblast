#pragma once

#include <kitfs/Resource.hpp>

#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace movieblast::media {

struct VideoFrame {
    std::uint32_t width { 0 };
    std::uint32_t height { 0 };
    std::uint64_t frameIndex { 0 };
    std::vector<std::uint8_t> rgbaPixels; // Tightly packed RGBA8888

    bool valid() const noexcept {
        return width > 0 && height > 0 &&
            rgbaPixels.size() >= static_cast<std::size_t>(width) * height * 4;
    }
};

// Thread-safe double-buffered video frame handoff from decode thread -> SDL3 UI thread.
class VideoFrameBuffer {
public:
    void publish(std::uint32_t width, std::uint32_t height, const std::uint8_t* rgbaData);
    bool copyLatest(VideoFrame& outFrame, std::uint64_t& lastSeenIndex) const;
    void clear();

private:
    mutable std::mutex mutex_;
    VideoFrame latest_;
    std::uint64_t counter_ { 0 };
};

struct MediaTrackInfo {
    int id { -1 };
    std::string name;
};

enum class PlaybackState : std::uint8_t {
    Idle = 0,
    Opening,
    Playing,
    Paused,
    Ended,
    Error,
};

class IMediaEngine {
public:
    virtual ~IMediaEngine() = default;

    virtual bool openResource(kitfs::Resource resource, std::string* errorOut = nullptr) = 0;
    virtual void close() = 0;

    virtual void play() = 0;
    virtual void pause() = 0;
    virtual void togglePause() = 0;
    virtual void seekToMs(std::int64_t timeMs) = 0;

    virtual void setVolume(int percent0to100) = 0;
    virtual int volume() const = 0;

    virtual PlaybackState state() const = 0;
    virtual std::int64_t currentTimeMs() const = 0;
    virtual std::int64_t durationMs() const = 0;
    virtual double videoFps() const = 0;

    virtual std::vector<MediaTrackInfo> audioTracks() const = 0;
    virtual int currentAudioTrack() const = 0;
    virtual void setAudioTrack(int trackId) = 0;

    virtual std::vector<MediaTrackInfo> embeddedSubtitleTracks() const = 0;
    virtual int currentEmbeddedSubtitleTrack() const = 0;
    virtual void setEmbeddedSubtitleTrack(int trackId) = 0;

    virtual VideoFrameBuffer& videoBuffer() noexcept = 0;
    virtual const VideoFrameBuffer& videoBuffer() const noexcept = 0;
    virtual std::string lastError() const = 0;
};

bool isSupportedVideoFilename(std::string_view filename) noexcept;

} // namespace movieblast::media
