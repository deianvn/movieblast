#pragma once

#include "media/MockMediaEngine.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

namespace movieblast::test {

class WorkerGate {
public:
    void block() { std::lock_guard lock(mutex_); blocked_ = true; entered = false; }
    void release() { { std::lock_guard lock(mutex_); blocked_ = false; } wake_.notify_all(); }
    void arrive() {
        std::unique_lock lock(mutex_);
        entered = true;
        wake_.notify_all();
        if (!wake_.wait_for(lock, std::chrono::seconds(4), [this] { return !blocked_; })) timedOut = true;
    }
    std::atomic<bool> entered { false }, timedOut { false };
private:
    std::mutex mutex_;
    std::condition_variable wake_;
    bool blocked_ { false };
};

struct SlowPlaybackControl {
    WorkerGate open, seek, close;
    std::mutex mutex;
    std::vector<std::int64_t> seeks;
    std::vector<std::string> urls;
    std::thread::id worker;
    std::atomic<bool> wrongThread { false };
    std::atomic<bool> failResource { false };
    std::atomic<bool> nativeVideo { false };
    void checkThread() { if (std::this_thread::get_id() != worker) wrongThread = true; }
};

struct ReleasePlaybackGates {
    std::shared_ptr<SlowPlaybackControl> control;
    ~ReleasePlaybackGates() { control->open.release(); control->seek.release(); control->close.release(); }
};

inline bool waitFor(const std::function<bool()>& ready) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (!ready() && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    return ready();
}

class SlowMediaBackend final : public media::IMediaEngine {
public:
    explicit SlowMediaBackend(std::shared_ptr<SlowPlaybackControl> control) : control_(std::move(control)) {
        control_->worker = std::this_thread::get_id();
    }
    bool openResource(kitfs::Resource source, std::string* error) override {
        check(); control_->open.arrive();
        if (control_->failResource.load()) { if (error) *error = "Simulated source failure"; return false; }
        return mock_.openResource(std::move(source), error);
    }
    bool openDirectUrl(const std::string& url, std::string* error) override {
        check(); control_->open.arrive();
        { std::lock_guard lock(control_->mutex); control_->urls.push_back(url); }
        return mock_.openDirectUrl(url, error);
    }
    void close() override { check(); control_->close.arrive(); mock_.close(); }
    void play() override { check(); mock_.play(); }
    void pause() override { check(); mock_.pause(); }
    void togglePause() override { check(); mock_.togglePause(); }
    void seekToMs(std::int64_t ms) override {
        check();
        { std::lock_guard lock(control_->mutex); control_->seeks.push_back(ms); }
        control_->seek.arrive(); mock_.seekToMs(ms);
    }
    void setVolume(int value) override { check(); mock_.setVolume(value); }
    int volume() const override { check(); return mock_.volume(); }
    media::PlaybackState state() const override { check(); return mock_.state(); }
    std::int64_t currentTimeMs() const override { check(); return mock_.currentTimeMs(); }
    std::int64_t durationMs() const override { check(); return mock_.durationMs(); }
    double videoFps() const override { check(); return mock_.videoFps(); }
    std::vector<media::MediaTrackInfo> audioTracks() const override { check(); return mock_.audioTracks(); }
    int currentAudioTrack() const override { check(); return mock_.currentAudioTrack(); }
    void setAudioTrack(int id) override { check(); mock_.setAudioTrack(id); }
    std::vector<media::MediaTrackInfo> embeddedSubtitleTracks() const override { check(); return mock_.embeddedSubtitleTracks(); }
    int currentEmbeddedSubtitleTrack() const override { check(); return mock_.currentEmbeddedSubtitleTrack(); }
    void setEmbeddedSubtitleTrack(int id) override { check(); mock_.setEmbeddedSubtitleTrack(id); }
    media::VideoFrameBuffer& videoBuffer() noexcept override { check(); return mock_.videoBuffer(); }
    const media::VideoFrameBuffer& videoBuffer() const noexcept override { check(); return mock_.videoBuffer(); }
    std::string lastError() const override { check(); return mock_.lastError(); }
    bool usesNativeVideoOutput() const noexcept override { check(); return control_->nativeVideo.load(); }
private:
    void check() const { control_->checkThread(); }
    std::shared_ptr<SlowPlaybackControl> control_;
    media::MockMediaEngine mock_;
};

} // namespace movieblast::test
