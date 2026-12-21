#pragma once

#include "media/MediaEngine.hpp"

#include <atomic>
#include <chrono>
#include <mutex>
#include <vector>

namespace movieblast::media {

// Deterministic mock media engine for automated tests and environments without LibVLC.
// Records every seekToMs() call so tests can prove zero seeks occur while scrubbing
// and exactly one seek occurs on commit.
class MockMediaEngine final : public IMediaEngine {
public:
    explicit MockMediaEngine(std::int64_t simulatedDurationMs = 600000); // 10 min default
    ~MockMediaEngine() override = default;

    bool openResource(kitfs::Resource resource, std::string* errorOut = nullptr) override;
    bool openDirectUrl(const std::string& url, std::string* errorOut = nullptr) override;
    void close() override;

    void play() override;
    void pause() override;
    void togglePause() override;
    void seekToMs(std::int64_t timeMs) override;

    void setVolume(int percent0to100) override;
    int volume() const override;

    PlaybackState state() const override;
    std::int64_t currentTimeMs() const override;
    std::int64_t durationMs() const override;
    double videoFps() const override { return 24.0; }

    std::vector<MediaTrackInfo> audioTracks() const override;
    int currentAudioTrack() const override;
    void setAudioTrack(int trackId) override;

    std::vector<MediaTrackInfo> embeddedSubtitleTracks() const override;
    int currentEmbeddedSubtitleTrack() const override;
    void setEmbeddedSubtitleTrack(int trackId) override;

    VideoFrameBuffer& videoBuffer() noexcept override { return videoBuffer_; }
    const VideoFrameBuffer& videoBuffer() const noexcept override { return videoBuffer_; }
    std::string lastError() const override { return lastError_; }

    // Test inspection helpers
    void advanceSimulatedMs(std::int64_t deltaMs);
    std::vector<std::int64_t> seekHistory() const;
    std::string openedUri() const;

private:
    void renderSyntheticFrame();

    mutable std::mutex mutex_;
    std::int64_t durationMs_ { 600000 };
    std::int64_t positionMs_ { 0 };
    PlaybackState state_ { PlaybackState::Idle };
    int volume_ { 85 };
    int audioTrack_ { 1 };
    int embeddedSubTrack_ { -1 };
    std::string openedUri_;
    std::string lastError_;
    std::vector<std::int64_t> seekHistory_;
    VideoFrameBuffer videoBuffer_;
};

} // namespace movieblast::media
