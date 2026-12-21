#include "subtitles/SubtitleRenderer.hpp"

#include <kit2d/text/Font.hpp>
#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>

namespace movieblast::subtitles {
namespace {
thread_local std::unique_ptr<kit2d::Font> font;

kit2d::Font& subtitleFont(float pixelSize) {
    if (!font) {
#if defined(__ANDROID__)
        // SDL opens APK assets through its Android IO adapter.
        font = std::make_unique<kit2d::Font>("fonts/NotoSans-Regular.ttf", pixelSize);
        for (const char* path : {
                 "/system/fonts/NotoNaskhArabic-Regular.ttf", "/system/fonts/NotoSansArabic-Regular.ttf",
                 "/system/fonts/NotoSansHebrew-Regular.ttf", "/system/fonts/NotoSansDevanagari-Regular.ttf",
                 "/system/fonts/NotoSansCJK-Regular.ttc" }) {
            font->addFallback(path);
        }
#else
        font = std::make_unique<kit2d::Font>(MOVIEBLAST_SUBTITLE_FONT_PATH, pixelSize);
#endif
    }
    font->setPixelSize(pixelSize);
    return *font;
}

void blend(std::uint8_t* dst, std::uint8_t r, std::uint8_t g, std::uint8_t b, unsigned alpha) {
    const unsigned oldAlpha = dst[3];
    const unsigned remaining = oldAlpha * (255 - alpha) / 255;
    const unsigned outAlpha = alpha + remaining;
    if (!outAlpha) return;
    dst[0] = static_cast<std::uint8_t>((r * alpha + dst[0] * remaining) / outAlpha);
    dst[1] = static_cast<std::uint8_t>((g * alpha + dst[1] * remaining) / outAlpha);
    dst[2] = static_cast<std::uint8_t>((b * alpha + dst[2] * remaining) / outAlpha);
    dst[3] = static_cast<std::uint8_t>(outAlpha);
}
}

void shutdownSubtitleRenderer() { font.reset(); }

RenderedSubtitleBitmap renderSubtitleUtf8(std::string_view text, int maxWidthPx, float fontSizePx) {
    RenderedSubtitleBitmap result;
    if (text.empty() || maxWidthPx <= 32 || !std::isfinite(fontSizePx) || fontSizePx <= 6) return result;
    try {
        const int padX = std::max(8, static_cast<int>(std::lround(fontSizePx * 0.63f)));
        const int padY = std::max(6, static_cast<int>(std::lround(fontSizePx * 0.37f)));
        const int radius = std::max(1, static_cast<int>(std::lround(fontSizePx * 0.05f)));
        if (maxWidthPx <= 2 * padX) return result;
        std::string normalized(text);
        normalized.erase(std::remove(normalized.begin(), normalized.end(), '\r'), normalized.end());
        auto glyphs = subtitleFont(fontSizePx).renderUtf8(normalized, maxWidthPx - 2 * padX,
            { 250, 250, 252, 255 }, kit2d::TextAlignment::Center);
        if (glyphs.width <= 0 || glyphs.height <= 0) return result;
        // SDL_ttf's wrapped surface spans the entire wrap width. Trim unused
        // side margins so the backdrop fits the longest centered line.
        int left = glyphs.width, right = -1;
        for (int y = 0; y < glyphs.height; ++y)
            for (int x = 0; x < glyphs.width; ++x)
                if (glyphs.rgbaPixels[(static_cast<std::size_t>(y) * glyphs.width + x) * 4 + 3] != 0) {
                    left = std::min(left, x);
                    right = std::max(right, x);
                }
        if (right < left) return result;
        const int contentWidth = right - left + 1;
        result.width = contentWidth + 2 * padX;
        result.height = glyphs.height + 2 * padY;
        const auto count = static_cast<std::size_t>(result.width) * result.height;
        result.rgbaPixels.resize(count * 4);
        std::vector<std::uint8_t> alpha(count, 0), horizontal(count, 0);
        for (int y = 0; y < result.height; ++y) {
            for (int x = 0; x < result.width; ++x) {
                const auto i = static_cast<std::size_t>(y) * result.width + x;
                auto* pixel = result.rgbaPixels.data() + i * 4;
                pixel[0] = 8; pixel[1] = 13; pixel[2] = 20; pixel[3] = 158;
                if (x >= padX && x < padX + contentWidth && y >= padY && y < padY + glyphs.height)
                    alpha[i] = glyphs.rgbaPixels[(static_cast<std::size_t>(y - padY) * glyphs.width + left + x - padX) * 4 + 3];
            }
        }
        // Dilate coverage in two short passes for a smooth black outline. Glyph
        // layout is performed once, so outline thickness cannot alter wrapping.
        for (int y = 0; y < result.height; ++y)
            for (int x = 0; x < result.width; ++x) {
                auto& a = horizontal[static_cast<std::size_t>(y) * result.width + x];
                for (int dx = -radius; dx <= radius; ++dx)
                    if (x + dx >= 0 && x + dx < result.width)
                        a = std::max(a, alpha[static_cast<std::size_t>(y) * result.width + x + dx]);
            }
        for (int y = 0; y < result.height; ++y)
            for (int x = 0; x < result.width; ++x) {
                std::uint8_t outline = 0;
                for (int dy = -radius; dy <= radius; ++dy)
                    if (y + dy >= 0 && y + dy < result.height)
                        outline = std::max(outline, horizontal[static_cast<std::size_t>(y + dy) * result.width + x]);
                const auto i = static_cast<std::size_t>(y) * result.width + x;
                auto* pixel = result.rgbaPixels.data() + i * 4;
                blend(pixel, 0, 0, 0, outline * 242u / 255u);
                blend(pixel, 250, 250, 252, alpha[i]);
            }
    } catch (const std::exception& error) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Subtitle font rendering failed: %s", error.what());
        return {};
    }
    return result;
}
}
