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
    std::lock_guard<std::mutex> lock(mutex_);
    latest_.width = width;
    latest_.height = height;
    latest_.rgbaPixels.resize(byteCount);
    std::memcpy(latest_.rgbaPixels.data(), rgbaData, byteCount);
    latest_.frameIndex = ++counter_;
}

bool VideoFrameBuffer::copyLatest(VideoFrame& outFrame, std::uint64_t& lastSeenIndex) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (counter_ == 0 || counter_ == lastSeenIndex || !latest_.valid()) {
        return false;
    }
    outFrame = latest_;
    lastSeenIndex = counter_;
    return true;
}

void VideoFrameBuffer::clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    latest_ = {};
    counter_ = 0;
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

} // namespace movieblast::media
