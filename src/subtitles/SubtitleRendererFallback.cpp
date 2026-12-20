#include "subtitles/SubtitleRenderer.hpp"

namespace movieblast::subtitles {

// Portable fallback when CoreText is unavailable (e.g. non-Apple Linux builds).
// Produces an empty bitmap so LibVLC's internal freetype/libass SPU overlay or HUD fallback handles display.
RenderedSubtitleBitmap renderSubtitleUtf8(std::string_view, int, float) {
    return {};
}

} // namespace movieblast::subtitles
