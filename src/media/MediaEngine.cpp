#include "media/MediaEngine.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>

namespace movieblast::media {

void VideoFrameBuffer::publish(
    std::uint32_t width,
    std::uint32_t height,
    const std::uint8_t* rgbaData
) {
    if (width == 0 || height == 0 || !rgbaData) {
        return;
    }
    const std::size_t byteCount = static_cast<std::size_t>(width) * height * 4;
    std::shared_ptr<VideoFrame> frame;
    {
        std::lock_guard lock(mutex_);
        for (auto& slot : pool_) {
            if (slot && slot.use_count() == 1) { frame = slot; break; }
        }
    }
    if (!frame) frame = std::make_shared<VideoFrame>();
    frame->width = width;
    frame->height = height;
    frame->rgbaPixels.resize(byteCount);
    std::memcpy(frame->rgbaPixels.data(), rgbaData, byteCount);
    std::shared_ptr<const VideoFrame> previous;
    std::lock_guard<std::mutex> lock(mutex_);
    bool pooled = false;
    for (const auto& slot : pool_) if (slot == frame) pooled = true;
    if (!pooled) {
        for (auto& slot : pool_) if (!slot) { slot = frame; break; }
    }
    frame->frameIndex = ++counter_;
    previous = std::move(latest_);
    latest_ = std::move(frame);
}

bool VideoFrameBuffer::copyLatest(VideoFrame& outFrame, std::uint64_t& lastSeenIndex) const {
    auto frame = acquireLatest(lastSeenIndex);
    if (!frame) return false;
    outFrame = *frame;
    return true;
}

std::shared_ptr<const VideoFrame> VideoFrameBuffer::acquireLatest(std::uint64_t& lastSeenIndex) const {
    std::unique_lock lock(mutex_, std::try_to_lock);
    if (!lock || !latest_ || counter_ == lastSeenIndex) return {};
    lastSeenIndex = counter_;
    return latest_;
}

void VideoFrameBuffer::clear() {
    std::shared_ptr<const VideoFrame> previous;
    decltype(pool_) previousPool;
    { std::lock_guard lock(mutex_); previous = std::move(latest_); previousPool.swap(pool_); }
}

bool isSupportedVideoFilename(std::string_view filename) noexcept {
    const auto dot = filename.rfind('.');
    if (dot == std::string_view::npos) {
        return false;
    }
    std::string ext(filename.substr(dot));
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });

    static constexpr std::array<std::string_view, 20> kVideoExts {
        ".mkv", ".mp4", ".m4v", ".avi", ".mov", ".webm", ".ts", ".m2ts", ".mts", ".mpg",
        ".mpeg", ".wmv", ".flv", ".ogv", ".3gp", ".vob", ".asf", ".divx", ".rmvb", ".f4v"
    };
    return std::find(kVideoExts.begin(), kVideoExts.end(), ext) != kVideoExts.end();
}

bool shouldUseFfmpegDemux(core::PlaybackMode mode, std::string_view uriOrFilename, bool remote) noexcept {
    if (mode == core::PlaybackMode::Ffmpeg) return true;
    if (mode == core::PlaybackMode::Vlc || !remote) return false;
    uriOrFilename = uriOrFilename.substr(0, uriOrFilename.find_first_of("?#"));
    const auto dot = uriOrFilename.rfind('.');
    if (dot == std::string_view::npos) return false;
    std::string ext(uriOrFilename.substr(dot));
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    // VLC 3's callback access advertises CAN_FASTSEEK=false even with a seek callback.
    // Its TS reader therefore skips duration probing and rejects time seeks. libavformat
    // supports both on our seekable KitFS streams without downloading the whole movie.
    return ext == ".ts" || ext == ".m2ts" || ext == ".mts";
}

} // namespace movieblast::media
