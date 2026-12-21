#include "media/MockMediaEngine.hpp"

#include <algorithm>

namespace movieblast::media {

MockMediaEngine::MockMediaEngine(std::int64_t simulatedDurationMs)
    : durationMs_(std::max<std::int64_t>(10000, simulatedDurationMs)) {
}

bool MockMediaEngine::openResource(kitfs::Resource resource, std::string* errorOut) {
    if (!resource.valid()) {
        if (errorOut) *errorOut = "Invalid media resource.";
        lastError_ = "Invalid media resource.";
        state_ = PlaybackState::Error;
        return false;
    }

    // Verify resource can be opened via KitFS (triggers auth/connection errors just like real VLC).
    auto stream = resource.openRead();
    if (!stream) {
        lastError_ = stream.error().message;
        if (errorOut) *errorOut = lastError_;
        state_ = PlaybackState::Error;
        return false;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    openedUri_ = resource.uriString();
    positionMs_ = 0;
    audioTrack_ = 1;
    embeddedSubTrack_ = 1; // Simulate MKV default internal subtitle stream until player configures it
    state_ = PlaybackState::Playing;
    seekHistory_.clear();
    lastError_.clear();
    renderSyntheticFrame();
    return true;
}

bool MockMediaEngine::openDirectUrl(const std::string& url, std::string* errorOut) {
    if (url.empty()) {
        lastError_ = "Direct stream URL cannot be empty.";
        if (errorOut) *errorOut = lastError_;
        state_ = PlaybackState::Error;
        return false;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    openedUri_ = url;
    positionMs_ = 0;
    audioTrack_ = 1;
    embeddedSubTrack_ = 1;
    state_ = PlaybackState::Playing;
    seekHistory_.clear();
    lastError_.clear();
    renderSyntheticFrame();
    return true;
}

void MockMediaEngine::close() {
    std::lock_guard<std::mutex> lock(mutex_);
    state_ = PlaybackState::Idle;
    openedUri_.clear();
    videoBuffer_.clear();
}

void MockMediaEngine::play() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (state_ == PlaybackState::Paused || state_ == PlaybackState::Ended) {
        state_ = PlaybackState::Playing;
    }
}

void MockMediaEngine::pause() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (state_ == PlaybackState::Playing) {
        state_ = PlaybackState::Paused;
    }
}

void MockMediaEngine::togglePause() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (state_ == PlaybackState::Playing) {
        state_ = PlaybackState::Paused;
    } else if (state_ == PlaybackState::Paused || state_ == PlaybackState::Ended) {
        state_ = PlaybackState::Playing;
    }
}

void MockMediaEngine::seekToMs(std::int64_t timeMs) {
    std::lock_guard<std::mutex> lock(mutex_);
    positionMs_ = std::clamp<std::int64_t>(timeMs, 0, durationMs_);
    seekHistory_.push_back(positionMs_);
    if (state_ == PlaybackState::Ended) {
        state_ = PlaybackState::Playing;
    }
    renderSyntheticFrame();
}

void MockMediaEngine::setVolume(int percent0to100) {
    std::lock_guard<std::mutex> lock(mutex_);
    volume_ = std::clamp(percent0to100, 0, 100);
}

int MockMediaEngine::volume() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return volume_;
}

PlaybackState MockMediaEngine::state() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return state_;
}

std::int64_t MockMediaEngine::currentTimeMs() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return positionMs_;
}

std::int64_t MockMediaEngine::durationMs() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return durationMs_;
}

std::vector<MediaTrackInfo> MockMediaEngine::audioTracks() const {
    return {
        { 1, "English (5.1 AC3)" },
        { 2, "Greek (Stereo AAC)" },
    };
}

int MockMediaEngine::currentAudioTrack() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return audioTrack_;
}

void MockMediaEngine::setAudioTrack(int trackId) {
    std::lock_guard<std::mutex> lock(mutex_);
    audioTrack_ = trackId;
}

std::vector<MediaTrackInfo> MockMediaEngine::embeddedSubtitleTracks() const {
    return {
        { -1, "Off" },
        { 1, "Embedded Track 1 (English)" },
    };
}

int MockMediaEngine::currentEmbeddedSubtitleTrack() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return embeddedSubTrack_;
}

void MockMediaEngine::setEmbeddedSubtitleTrack(int trackId) {
    std::lock_guard<std::mutex> lock(mutex_);
    embeddedSubTrack_ = trackId;
}

void MockMediaEngine::advanceSimulatedMs(std::int64_t deltaMs) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (state_ != PlaybackState::Playing || deltaMs <= 0) {
        return;
    }
    positionMs_ = std::min(durationMs_, positionMs_ + deltaMs);
    if (positionMs_ >= durationMs_) {
        state_ = PlaybackState::Ended;
    }
    renderSyntheticFrame();
}

std::vector<std::int64_t> MockMediaEngine::seekHistory() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return seekHistory_;
}

std::string MockMediaEngine::openedUri() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return openedUri_;
}

void MockMediaEngine::renderSyntheticFrame() {
    constexpr std::uint32_t kW = 320;
    constexpr std::uint32_t kH = 180;
    std::vector<std::uint8_t> pixels(kW * kH * 4, 255);
    const std::uint32_t seg = static_cast<std::uint32_t>(positionMs_ / 10000);
    const std::uint8_t baseR = static_cast<std::uint8_t>(28 + (seg * 37) % 160);
    const std::uint8_t baseG = static_cast<std::uint8_t>(42 + (seg * 61) % 150);
    const std::uint8_t baseB = static_cast<std::uint8_t>(78 + (seg * 29) % 140);

    for (std::uint32_t y = 0; y < kH; ++y) {
        for (std::uint32_t x = 0; x < kW; ++x) {
            const std::size_t idx = (y * kW + x) * 4;
            pixels[idx + 0] = static_cast<std::uint8_t>((baseR + x / 4) & 0xFFu);
            pixels[idx + 1] = static_cast<std::uint8_t>((baseG + y / 3) & 0xFFu);
            pixels[idx + 2] = baseB;
            pixels[idx + 3] = 255;
        }
    }
    videoBuffer_.publish(kW, kH, pixels.data());
}

} // namespace movieblast::media
