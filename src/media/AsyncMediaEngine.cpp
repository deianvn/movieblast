#include "media/AsyncMediaEngine.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <utility>
#include <stdexcept>
#include <cstdlib>
#if defined(__APPLE__) || defined(__ANDROID__) || defined(__linux__)
#include <pthread.h>
#endif

namespace movieblast::media {
using namespace std::chrono_literals;

AsyncMediaEngine::AsyncMediaEngine(Factory factory) : factory_(std::move(factory)), worker_([this] { workerLoop(); }) {}

AsyncMediaEngine::~AsyncMediaEngine() {
    {
        std::lock_guard lock(commandsMutex_);
        stopping_ = true;
        ++generation_;
    }
    wake_.notify_one();
    if (worker_.joinable()) worker_.join(); // Shutdown only; never in an input handler.
}

std::shared_ptr<const AsyncMediaEngine::Snapshot> AsyncMediaEngine::snapshot() const {
    return std::atomic_load_explicit(&snapshot_, std::memory_order_acquire);
}

void AsyncMediaEngine::publish(Snapshot value, std::uint64_t generation) {
    auto next = std::make_shared<const Snapshot>(std::move(value));
    std::lock_guard lock(commandsMutex_);
    if (generation == generation_.load() && !stopping_) {
        std::atomic_store_explicit(&snapshot_, std::move(next), std::memory_order_release);
    }
}

void AsyncMediaEngine::setPlaybackMode(core::PlaybackMode mode) {
    std::lock_guard lock(commandsMutex_);
    mode_ = mode;
}

void AsyncMediaEngine::submitSource(Source source) {
    {
        std::lock_guard lock(commandsMutex_);
        ++generation_;
        source.mode = mode_;
        pending_ = {};
        const bool closed = source.close;
        pending_.source = std::move(source);
        desiredPaused_ = false;
        seekPending_ = false;
        desiredPosition_ = 0;
        auto view = std::make_shared<Snapshot>();
        view->state = closed ? PlaybackState::Idle : PlaybackState::Opening;
        std::atomic_store_explicit(&snapshot_, std::shared_ptr<const Snapshot>(std::move(view)), std::memory_order_release);
    }
    wake_.notify_one();
}

bool AsyncMediaEngine::openResource(kitfs::Resource resource, std::string* errorOut) {
    if (!resource.valid()) { if (errorOut) *errorOut = "Invalid media resource."; return false; }
    submitSource({ std::move(resource), {}, core::PlaybackMode::Auto, false });
    if (errorOut) errorOut->clear();
    return true; // Accepted. Connection/decode errors arrive through the status snapshot.
}

bool AsyncMediaEngine::openDirectUrl(const std::string& url, std::string* errorOut) {
    if (url.empty()) { if (errorOut) *errorOut = "Empty media URL."; return false; }
    submitSource({ {}, url, core::PlaybackMode::Auto, false });
    if (errorOut) errorOut->clear();
    return true;
}

void AsyncMediaEngine::close() { submitSource({ {}, {}, core::PlaybackMode::Auto, true }); }
void AsyncMediaEngine::play() { desiredPaused_ = false; { std::lock_guard lock(commandsMutex_); pending_.paused = false; } wake_.notify_one(); }
void AsyncMediaEngine::pause() { desiredPaused_ = true; { std::lock_guard lock(commandsMutex_); pending_.paused = true; } wake_.notify_one(); }
void AsyncMediaEngine::togglePause() {
    const auto current = state();
    if (current == PlaybackState::Ended || current == PlaybackState::Idle || desiredPaused_.load()) play();
    else pause();
}
void AsyncMediaEngine::seekToMs(std::int64_t timeMs) {
    {
        std::lock_guard lock(commandsMutex_);
        pending_.seek = std::max<std::int64_t>(0, timeMs);
        desiredPosition_ = *pending_.seek;
        seekPending_ = true;
    }
    wake_.notify_one();
}
void AsyncMediaEngine::setVolume(int percent) { desiredVolume_ = std::clamp(percent, 0, 100); { std::lock_guard lock(commandsMutex_); pending_.volume = desiredVolume_.load(); } wake_.notify_one(); }
void AsyncMediaEngine::setAudioTrack(int id) { { std::lock_guard lock(commandsMutex_); pending_.audio = id; } wake_.notify_one(); }
void AsyncMediaEngine::setEmbeddedSubtitleTrack(int id) { { std::lock_guard lock(commandsMutex_); pending_.subtitle = id; } wake_.notify_one(); }
PlaybackState AsyncMediaEngine::state() const { return snapshot()->state; }
std::int64_t AsyncMediaEngine::currentTimeMs() const { return seekPending_.load() ? desiredPosition_.load() : snapshot()->position; }
std::int64_t AsyncMediaEngine::durationMs() const { return snapshot()->duration; }
double AsyncMediaEngine::videoFps() const { return snapshot()->fps; }
int AsyncMediaEngine::currentAudioTrack() const { return snapshot()->audio; }
int AsyncMediaEngine::currentEmbeddedSubtitleTrack() const { return snapshot()->subtitle; }
std::vector<MediaTrackInfo> AsyncMediaEngine::audioTracks() const { return snapshot()->audioTracks; }
std::vector<MediaTrackInfo> AsyncMediaEngine::embeddedSubtitleTracks() const { return snapshot()->subtitles; }
std::string AsyncMediaEngine::lastError() const { return snapshot()->error; }
std::string AsyncMediaEngine::playbackModeDescription() const { return snapshot()->description; }
std::string AsyncMediaEngine::takePlaybackNotice() {
    const auto view = snapshot();
    if (view->noticeSerial == 0 || view->noticeSerial == consumedNotice_) return {};
    consumedNotice_ = view->noticeSerial;
    return view->notice;
}

void AsyncMediaEngine::workerLoop() {
#if defined(__APPLE__)
    pthread_setname_np("MB-Playback");
#elif defined(__ANDROID__) || defined(__linux__)
    pthread_setname_np(pthread_self(), "MB-Playback");
#endif
    std::unique_ptr<IMediaEngine> backend;
    std::uint64_t activeGeneration = 0, frameIndex = 0, noticeSerial = 0;
    Snapshot view;
    bool opened = false;
    std::optional<std::int64_t> latestSeek, inFlightSeek;
    auto seekSent = std::chrono::steady_clock::now() - 2s;
    auto tracksRead = seekSent;
    while (true) {
        Commands commands;
        std::uint64_t commandGeneration;
        {
            std::unique_lock lock(commandsMutex_);
            wake_.wait_for(lock, 25ms, [this] { return stopping_ || !pending_.empty(); });
            if (stopping_) break;
            commandGeneration = generation_.load();
            commands = std::move(pending_);
            pending_ = {};
        }
        try {
            if (commands.source) {
                activeGeneration = commandGeneration;
                latestSeek.reset();
                inFlightSeek.reset();
                frameIndex = 0;
                view = {};
                if (!backend && !commands.source->close) backend = factory_(frames_);
                if (activeGeneration != generation_.load()) continue;
                if (commands.source->close) {
                    if (backend) backend->close();
                    frames_->clear();
                    opened = false;
                    publish(view, activeGeneration);
                    continue;
                }
                if (!backend) throw std::runtime_error("Playback backend is unavailable.");
                backend->setPlaybackMode(commands.source->mode);
                backend->setVolume(desiredVolume_.load());
                std::string error;
                opened = commands.source->resource.valid()
                    ? backend->openResource(commands.source->resource, &error)
                    : backend->openDirectUrl(commands.source->url, &error);
                if (!opened) {
                    view.state = PlaybackState::Error;
                    view.error = error.empty() ? backend->lastError() : error;
                    view.notice = "PLAYBACK ERROR: " + view.error;
                    view.noticeSerial = ++noticeSerial;
                    publish(view, activeGeneration);
                    continue;
                }
                tracksRead = std::chrono::steady_clock::now() - 1s;
            }
            if (!backend || !opened || commandGeneration != activeGeneration || activeGeneration != generation_.load()) continue;
            if (commands.seek) latestSeek = commands.seek;
            if (commands.volume) backend->setVolume(*commands.volume);
            if (commands.audio) backend->setAudioTrack(*commands.audio);
            if (commands.subtitle) backend->setEmbeddedSubtitleTrack(*commands.subtitle);
            const auto now = std::chrono::steady_clock::now();
            const bool acknowledged = inFlightSeek && std::llabs(view.position - *inFlightSeek) <= 1000;
            if (latestSeek && (!inFlightSeek || (acknowledged && now - seekSent >= 80ms) || now - seekSent >= 1500ms)) {
                inFlightSeek = latestSeek;
                latestSeek.reset();
                seekSent = now;
                backend->seekToMs(*inFlightSeek);
            }
            if (commands.paused) *commands.paused ? backend->pause() : backend->play();
            backend->update();
            if (activeGeneration != generation_.load()) continue;
            view.state = backend->state();
            view.nativeVideo = backend->usesNativeVideoOutput();
            view.position = backend->currentTimeMs();
            view.duration = backend->durationMs();
            view.audio = backend->currentAudioTrack();
            view.subtitle = backend->currentEmbeddedSubtitleTrack();
            view.description = backend->playbackModeDescription();
            view.error = backend->lastError();
            if (now - tracksRead >= 250ms) {
                view.audioTracks = backend->audioTracks();
                view.subtitles = backend->embeddedSubtitleTracks();
                view.fps = backend->videoFps();
                tracksRead = now;
            }
            if (auto notice = backend->takePlaybackNotice(); !notice.empty()) {
                view.notice = std::move(notice);
                view.noticeSerial = ++noticeSerial;
            }
            // Production VLC publishes directly into frames_. Other backends can
            // retain their own handoff, which is copied here off the UI thread.
            if (&backend->videoBuffer() != frames_.get()) {
                if (auto frame = backend->videoBuffer().acquireLatest(frameIndex)) {
                    frames_->publish(frame->width, frame->height, frame->rgbaPixels.data());
                }
            }
            publish(view, activeGeneration);
            if (inFlightSeek && std::llabs(view.position - *inFlightSeek) <= 1000) {
                std::lock_guard lock(commandsMutex_);
                if (activeGeneration == generation_.load() && !pending_.seek &&
                    desiredPosition_.load() == *inFlightSeek) seekPending_ = false;
            }
        } catch (const std::exception& error) {
            opened = false;
            view.state = PlaybackState::Error;
            view.error = error.what();
            view.notice = "PLAYBACK ERROR: " + view.error;
            view.noticeSerial = ++noticeSerial;
            publish(view, commandGeneration);
        }
    }
    if (backend) backend->close();
}

} // namespace movieblast::media
