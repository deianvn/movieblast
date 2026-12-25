#include "platform/AppPlatform.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace movieblast::platform {
namespace {

void upload(kit2d::Texture& texture, int width, int height, const std::vector<std::uint8_t>& pixels,
            kit2d::BlendMode blend = kit2d::BlendMode::Opaque) {
    if (width <= 0 || height <= 0 || pixels.size() / 4 / width < static_cast<std::size_t>(height))
        throw std::invalid_argument("Incomplete video texture");
    if (texture.getSize().x != width || texture.getSize().y != height)
        texture = kit2d::Texture::streaming(width, height, kit2d::TextureFilter::Linear, blend);
    texture.updateRgba(pixels.data(), static_cast<std::size_t>(width) * 4);
}

} // namespace

void AppPlatform::uploadVideoFrame(const media::VideoFrame& frame) {
    if (frame.valid()) upload(videoTexture_, frame.width, frame.height, frame.rgbaPixels);
}

void AppPlatform::renderVideoFrame(int x, int y, int width, int height) {
    graphics_.draw(videoTexture_, {x, y, width, height});
}

void AppPlatform::clearVideoFrame() {
    videoTexture_ = {};
}

void AppPlatform::uploadThumbnail(const media::ThumbnailImage& thumb) {
    if (!thumb.valid()) return;
    upload(thumbTexture_, thumb.width, thumb.height, thumb.rgbaPixels);
    uploadedThumbSeg_ = thumb.segmentIndex;
}

void AppPlatform::renderThumbnail(int x, int y, int width, int height) {
    graphics_.draw(thumbTexture_, {x, y, width, height});
}

void AppPlatform::clearThumbnail() {
    thumbTexture_ = {};
    uploadedThumbSeg_ = -1;
}

void AppPlatform::uploadSubtitle(const subtitles::RenderedSubtitleBitmap& bitmap, float pixelScale) {
    if (bitmap.empty()) {
        clearSubtitle();
        return;
    }
    if (bitmap.width <= 0 || bitmap.height <= 0 ||
        bitmap.rgbaPixels.size() / 4 / static_cast<std::size_t>(bitmap.width) < static_cast<std::size_t>(bitmap.height)) {
        throw std::invalid_argument("Incomplete subtitle texture");
    }
    // Reuse a single GPU streaming texture that only grows (rounded to 256x128 blocks)
    // so cue changes only run a fast sub-rect glTexSubImage2D with zero GPU texture reallocation.
    const auto cap = subtitleTexture_.getSize();
    if (!subtitleTexture_ || cap.x < bitmap.width || cap.y < bitmap.height) {
        const int newW = std::max(cap.x, ((bitmap.width + 255) / 256) * 256);
        const int newH = std::max(cap.y, ((bitmap.height + 127) / 128) * 128);
        subtitleTexture_ = kit2d::Texture::streaming(newW, newH, kit2d::TextureFilter::Linear, kit2d::BlendMode::Alpha);
    }
    subtitleTexture_.updateRgbaRegion(
        { 0, 0, bitmap.width, bitmap.height },
        bitmap.rgbaPixels.data(),
        static_cast<std::size_t>(bitmap.width) * 4
    );
    subtitleActiveWidth_ = bitmap.width;
    subtitleActiveHeight_ = bitmap.height;
    subtitlePixelScale_ = std::max(0.1f, pixelScale);
}

void AppPlatform::renderSubtitle(int centerX, int bottomY) {
    if (!hasSubtitle()) return;
    const int width = static_cast<int>(std::lround(subtitleActiveWidth_ / subtitlePixelScale_));
    const int height = static_cast<int>(std::lround(subtitleActiveHeight_ / subtitlePixelScale_));
    const kit2d::TextureView view(subtitleTexture_, { 0, 0, subtitleActiveWidth_, subtitleActiveHeight_ });
    graphics_.draw(view, {centerX - width / 2, bottomY - height, width, height});
}

void AppPlatform::clearSubtitle() {
    subtitleActiveWidth_ = 0;
    subtitleActiveHeight_ = 0;
}

} // namespace movieblast::platform
