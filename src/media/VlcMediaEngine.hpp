#pragma once

#if MOVIEBLAST_HAS_LIBVLC

#include "core/BufferedVfsStream.hpp"
#include "media/MediaEngine.hpp"

#include <vlc/vlc.h>
#if defined(__ANDROID__)
#include <jni.h>
#endif

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace movieblast::media {

// LibVLC 3.x playback engine streaming directly from KitFS (SMB/SMBS, WebDAV/WebDAVS, FTP, Local)
// via libvlc_media_new_callbacks + BufferedVfsStream. Android renders to native surfaces;
// desktop delivers RGBA frames to VideoFrameBuffer. Audio and codecs remain in LibVLC.
class VlcMediaEngine final : public IMediaEngine {
public:
    explicit VlcMediaEngine(std::shared_ptr<VideoFrameBuffer> frames = std::make_shared<VideoFrameBuffer>());
    ~VlcMediaEngine() override;

    VlcMediaEngine(const VlcMediaEngine&) = delete;
    VlcMediaEngine& operator=(const VlcMediaEngine&) = delete;

    bool isInitialized() const noexcept { return vlc_ != nullptr; }
    bool usesNativeVideoOutput() const noexcept override {
#if defined(__ANDROID__)
        return true;
#else
        return false;
#endif
    }

    void setPlaybackMode(core::PlaybackMode mode) override { playbackMode_ = mode; }
    std::string playbackModeDescription() const override { return usingFfmpegDemux_ ? "VLC + FFmpeg" : "VLC"; }
    std::string takePlaybackNotice() override;
    void update() override;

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
    double videoFps() const override;

    std::vector<MediaTrackInfo> audioTracks() const override;
    int currentAudioTrack() const override;
    void setAudioTrack(int trackId) override;

    std::vector<MediaTrackInfo> embeddedSubtitleTracks() const override;
    int currentEmbeddedSubtitleTrack() const override;
    void setEmbeddedSubtitleTrack(int trackId) override;

    VideoFrameBuffer& videoBuffer() noexcept override { return *videoBuffer_; }
    const VideoFrameBuffer& videoBuffer() const noexcept override { return *videoBuffer_; }
    std::string lastError() const override;

    libvlc_instance_t* rawInstance() const noexcept { return vlc_; }

private:
    struct StreamOpaque {
        kitfs::Resource resource;
        std::mutex activeMutex;
        std::vector<std::shared_ptr<core::BufferedVfsStream>> liveStreams;
        std::atomic<bool> shuttingDown { false };

        void cancelAll();
    };

    struct OpenStreamHandle {
        std::shared_ptr<core::BufferedVfsStream> stream;
    };

    static int mediaOpenCb(void* opaque, void** datap, std::uint64_t* sizep);
    static ssize_t mediaReadCb(void* opaque, unsigned char* buf, std::size_t len);
    static int mediaSeekCb(void* opaque, std::uint64_t offset);
    static void mediaCloseCb(void* opaque);

    static unsigned videoFormatSetupCb(
        void** opaque,
        char* chroma,
        unsigned* width,
        unsigned* height,
        unsigned* pitches,
        unsigned* lines
    );
    static void videoFormatCleanupCb(void* opaque);
    static void* videoLockCb(void* opaque, void** planes);
    static void videoUnlockCb(void* opaque, void* picture, void* const* planes);
    static void videoDisplayCb(void* opaque, void* picture);

    bool startPlayerForCurrentMedia(std::string* errorOut);
    void applyMediaOptions(std::string_view name, bool remote);
    bool retryWithOtherReader();
    bool inputFailed() const;

    libvlc_instance_t* vlc_ { nullptr };
    libvlc_media_player_t* player_ { nullptr };
    libvlc_media_t* media_ { nullptr };
#if defined(__ANDROID__)
    jobject androidVideoWindow_ { nullptr };
    jfieldID androidSurfaceGenerationField_ { nullptr };
    int androidSurfaceGeneration_ { 0 };
    int suspendedVideoTrack_ { -1 };
    std::chrono::steady_clock::time_point lastStatsAt_;
#endif
    std::shared_ptr<StreamOpaque> streamOpaque_;

    mutable std::mutex stateMutex_;
    std::string lastError_;
    int volume_ { 90 };
    core::PlaybackMode playbackMode_ { core::PlaybackMode::Auto };
    bool usingFfmpegDemux_ { false };
    std::optional<std::int64_t> pendingSeekMs_;
    kitfs::Resource sourceResource_;
    std::string sourceUrl_;
    std::string playbackNotice_;
    bool fallbackAttempted_ { false };
    bool playbackErrorReported_ { false };
    bool pauseRequested_ { false };
    bool pauseWhenReady_ { false };
    std::int64_t lastGoodPositionMs_ { 0 };

    std::mutex decodeMutex_;
    std::uint32_t frameWidth_ { 0 };
    std::uint32_t frameHeight_ { 0 };
    std::vector<std::uint8_t> decodeBuffer_;
    std::shared_ptr<VideoFrameBuffer> videoBuffer_;
};

} // namespace movieblast::media

#endif // MOVIEBLAST_HAS_LIBVLC
