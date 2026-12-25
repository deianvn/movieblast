#pragma once

#include "media/MediaEngine.hpp"

#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <optional>
#include <thread>

namespace movieblast::media {

// The UI only writes a bounded mailbox and reads immutable snapshots. The worker
// owns the backend, including every VLC call, open/close, and automatic fallback.
class AsyncMediaEngine final : public IMediaEngine {
public:
    using Factory = std::function<std::unique_ptr<IMediaEngine>(std::shared_ptr<VideoFrameBuffer>)>;
    explicit AsyncMediaEngine(Factory factory);
    ~AsyncMediaEngine() override;

    void setPlaybackMode(core::PlaybackMode mode) override;
    std::string playbackModeDescription() const override;
    std::string takePlaybackNotice() override;
    bool usesNativeVideoOutput() const noexcept override { return snapshot()->nativeVideo; }
    bool openResource(kitfs::Resource resource, std::string* errorOut = nullptr) override;
    bool openDirectUrl(const std::string& url, std::string* errorOut = nullptr) override;
    void close() override;
    void play() override;
    void pause() override;
    void togglePause() override;
    void seekToMs(std::int64_t timeMs) override;
    void setVolume(int percent) override;
    int volume() const override { return desiredVolume_.load(); }
    PlaybackState state() const override;
    std::int64_t currentTimeMs() const override;
    std::int64_t durationMs() const override;
    double videoFps() const override;
    std::vector<MediaTrackInfo> audioTracks() const override;
    int currentAudioTrack() const override;
    void setAudioTrack(int id) override;
    std::vector<MediaTrackInfo> embeddedSubtitleTracks() const override;
    int currentEmbeddedSubtitleTrack() const override;
    void setEmbeddedSubtitleTrack(int id) override;
    VideoFrameBuffer& videoBuffer() noexcept override { return *frames_; }
    const VideoFrameBuffer& videoBuffer() const noexcept override { return *frames_; }
    std::string lastError() const override;

private:
    struct Snapshot {
        PlaybackState state { PlaybackState::Idle };
        bool nativeVideo { false };
        std::int64_t position { 0 }, duration { 0 };
        double fps { 0 };
        int audio { -1 }, subtitle { -1 };
        std::vector<MediaTrackInfo> audioTracks, subtitles;
        std::string description, error, notice;
        std::uint64_t noticeSerial { 0 };
    };
    struct Source {
        kitfs::Resource resource;
        std::string url;
        core::PlaybackMode mode { core::PlaybackMode::Auto };
        bool close { false };
    };
    struct Commands {
        std::optional<Source> source;
        std::optional<std::int64_t> seek;
        std::optional<bool> paused;
        std::optional<int> volume, audio, subtitle;
        bool empty() const { return !source && !seek && !paused && !volume && !audio && !subtitle; }
    };
    void submitSource(Source source);
    void workerLoop();
    void publish(Snapshot snapshot, std::uint64_t generation);
    std::shared_ptr<const Snapshot> snapshot() const;

    Factory factory_;
    std::shared_ptr<VideoFrameBuffer> frames_ { std::make_shared<VideoFrameBuffer>() };
    std::shared_ptr<const Snapshot> snapshot_ { std::make_shared<Snapshot>() };
    mutable std::mutex commandsMutex_;
    std::condition_variable wake_;
    Commands pending_;
    core::PlaybackMode mode_ { core::PlaybackMode::Auto };
    std::atomic<std::uint64_t> generation_ { 0 };
    std::atomic<int> desiredVolume_ { 90 };
    std::atomic<bool> desiredPaused_ { false };
    std::atomic<bool> seekPending_ { false };
    std::atomic<std::int64_t> desiredPosition_ { 0 };
    bool stopping_ { false };
    std::uint64_t consumedNotice_ { 0 }; // UI thread only.
    std::thread worker_;
};

} // namespace movieblast::media
