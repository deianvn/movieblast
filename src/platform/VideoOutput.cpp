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
    upload(subtitleTexture_, bitmap.width, bitmap.height, bitmap.rgbaPixels, kit2d::BlendMode::Alpha);
    subtitlePixelScale_ = std::max(0.1f, pixelScale);
}

void AppPlatform::renderSubtitle(int centerX, int bottomY) {
    if (!subtitleTexture_) return;
    const auto size = subtitleTexture_.getSize();
    const int width = static_cast<int>(std::lround(size.x / subtitlePixelScale_));
    const int height = static_cast<int>(std::lround(size.y / subtitlePixelScale_));
    graphics_.draw(subtitleTexture_, {centerX - width / 2, bottomY - height, width, height});
}

void AppPlatform::clearSubtitle() {
    subtitleTexture_ = {};
}

} // namespace movieblast::platform
