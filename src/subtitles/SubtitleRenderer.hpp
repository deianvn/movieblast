#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace movieblast::subtitles {

struct RenderedSubtitleBitmap {
    int width { 0 };
    int height { 0 };
    std::vector<std::uint8_t> rgbaPixels; // Tightly packed RGBA8888 (4 bytes/pixel)

    bool empty() const noexcept { return width <= 0 || height <= 0 || rgbaPixels.empty(); }
};

// Renders arbitrary UTF-8 multi-line subtitle text (including Greek CP1253, Cyrillic CP1251,
// Hebrew, Arabic, Latin Extended, CJK) with Netflix-style clean white fill + crisp black outline
// and translucent backdrop into an RGBA bitmap ready for GPU texture upload.
RenderedSubtitleBitmap renderSubtitleUtf8(
    std::string_view utf8Text,
    int maxWidthPx = 1100,
    float fontSizePx = 38.0f
);

// Release cached fonts on their creating thread before platform shutdown.
void shutdownSubtitleRenderer();

} // namespace movieblast::subtitles
