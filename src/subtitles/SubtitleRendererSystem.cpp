#include "subtitles/SubtitleRenderer.hpp"
#include <kit2d/text/SystemCaption.hpp>

#include <utility>

namespace movieblast::subtitles {

RenderedSubtitleBitmap renderSubtitleUtf8(std::string_view text, int maxWidth, float fontSize) {
    auto bitmap = kit2d::renderSystemCaption(text, maxWidth, fontSize);
    return {bitmap.width, bitmap.height, std::move(bitmap.rgbaPixels)};
}

void shutdownSubtitleRenderer() {}

} // namespace movieblast::subtitles
