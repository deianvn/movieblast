#include "subtitles/SubtitleRenderer.hpp"

#include <kitfs/ui/BitmapFont.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace movieblast::subtitles {
void shutdownSubtitleRenderer() {}
namespace {

std::vector<char32_t> decodeUtf8Codepoints(std::string_view utf8) {
    std::vector<char32_t> out;
    out.reserve(utf8.size());
    std::size_t i = 0;
    while (i < utf8.size()) {
        const char32_t cp = kitfs::ui::decodeNextUtf8(utf8, i);
        if (cp != U'\r') {
            out.push_back(cp);
        }
    }
    return out;
}

std::vector<std::vector<char32_t>> wrapSubtitleLines(
    const std::vector<char32_t>& cps,
    std::size_t maxCharsPerLine
) {
    std::vector<std::vector<char32_t>> lines;
    std::vector<char32_t> current;

    auto flushCurrent = [&]() {
        while (!current.empty() && current.back() == U' ') current.pop_back();
        if (!current.empty()) {
            lines.push_back(std::move(current));
            current.clear();
        }
    };

    std::size_t i = 0;
    while (i < cps.size()) {
        if (cps[i] == U'\n') {
            flushCurrent();
            ++i;
            continue;
        }
        // Extract next word
        while (i < cps.size() && cps[i] == U' ') ++i;
        const std::size_t start = i;
        while (i < cps.size() && cps[i] != U' ' && cps[i] != U'\n') ++i;
        const std::size_t wordLen = i - start;
        if (wordLen == 0) continue;

        if (!current.empty() && current.size() + 1 + wordLen > maxCharsPerLine) {
            flushCurrent();
        }
        if (!current.empty()) {
            current.push_back(U' ');
        }
        for (std::size_t k = 0; k < wordLen; ++k) {
            if (current.size() >= maxCharsPerLine) {
                flushCurrent();
            }
            current.push_back(cps[start + k]);
        }
    }
    flushCurrent();
    return lines;
}

void blendPixel(
    std::vector<std::uint8_t>& rgba,
    int imgW,
    int imgH,
    int x,
    int y,
    std::uint8_t r,
    std::uint8_t g,
    std::uint8_t b,
    std::uint8_t a
) noexcept {
    if (x < 0 || y < 0 || x >= imgW || y >= imgH || a == 0) return;
    const std::size_t off = (static_cast<std::size_t>(y) * static_cast<std::size_t>(imgW) +
        static_cast<std::size_t>(x)) * 4u;
    const float srcA = static_cast<float>(a) / 255.0f;
    const float dstA = static_cast<float>(rgba[off + 3]) / 255.0f;
    const float outA = srcA + dstA * (1.0f - srcA);
    if (outA <= 0.0f) return;

    auto mix = [&](std::uint8_t s, std::uint8_t d) -> std::uint8_t {
        const float v = (static_cast<float>(s) * srcA + static_cast<float>(d) * dstA * (1.0f - srcA)) / outA;
        return static_cast<std::uint8_t>(std::clamp(std::lround(v), 0l, 255l));
    };
    rgba[off + 0] = mix(r, rgba[off + 0]);
    rgba[off + 1] = mix(g, rgba[off + 1]);
    rgba[off + 2] = mix(b, rgba[off + 2]);
    rgba[off + 3] = static_cast<std::uint8_t>(std::clamp(std::lround(outA * 255.0f), 0l, 255l));
}

} // namespace

// Portable Unicode (ASCII + Cyrillic + Greek + Latin-Extended) subtitle rasterizer
// for Android and Linux builds where macOS CoreText is not present.
RenderedSubtitleBitmap renderSubtitleUtf8(
    std::string_view utf8Text,
    int maxWidthPx,
    float fontSizePx
) {
    RenderedSubtitleBitmap bmp;
    if (utf8Text.empty() || maxWidthPx <= 32) {
        return bmp;
    }

    const int scale = std::clamp(static_cast<int>(std::lround(fontSizePx / 9.0f)), 2, 5);
    const int glyphAdvance = 6 * scale;
    const int glyphHeight = 7 * scale;
    const int lineSpacing = glyphHeight + std::max(6, scale * 3);
    const int padX = std::max(14, scale * 6);
    const int padY = std::max(10, scale * 4);

    const std::size_t maxChars = static_cast<std::size_t>(
        std::max(12, (maxWidthPx - padX * 2) / std::max(1, glyphAdvance))
    );
    const auto cps = decodeUtf8Codepoints(utf8Text);
    const auto lines = wrapSubtitleLines(cps, maxChars);
    if (lines.empty()) {
        return bmp;
    }

    std::size_t longestLine = 0;
    for (const auto& line : lines) {
        longestLine = std::max(longestLine, line.size());
    }

    const int contentW = static_cast<int>(longestLine) * glyphAdvance;
    const int contentH = static_cast<int>(lines.size() - 1) * lineSpacing + glyphHeight;
    const int imgW = std::min(maxWidthPx, contentW + padX * 2);
    const int imgH = contentH + padY * 2;
    if (imgW <= 0 || imgH <= 0) {
        return bmp;
    }

    bmp.width = imgW;
    bmp.height = imgH;
    bmp.rgbaPixels.assign(static_cast<std::size_t>(imgW) * static_cast<std::size_t>(imgH) * 4u, 0u);

    // Translucent cinema subtitle pill background
    for (int y = 0; y < imgH; ++y) {
        for (int x = 0; x < imgW; ++x) {
            const bool corner = ((x < 4 || x >= imgW - 4) && (y < 4 || y >= imgH - 4));
            if (corner) continue;
            const std::size_t off = (static_cast<std::size_t>(y) * static_cast<std::size_t>(imgW) +
                static_cast<std::size_t>(x)) * 4u;
            bmp.rgbaPixels[off + 0] = 8;
            bmp.rgbaPixels[off + 1] = 10;
            bmp.rgbaPixels[off + 2] = 16;
            bmp.rgbaPixels[off + 3] = 188;
        }
    }

    // Draw each line centered with crisp 1-pixel drop shadow outline
    for (std::size_t li = 0; li < lines.size(); ++li) {
        const auto& line = lines[li];
        const int lineW = static_cast<int>(line.size()) * glyphAdvance;
        const int startX = (imgW - lineW) / 2;
        const int startY = padY + static_cast<int>(li) * lineSpacing;

        for (std::size_t ci = 0; ci < line.size(); ++ci) {
            const auto& glyph = kitfs::ui::lookupGlyph5x7(line[ci]);
            const int gx = startX + static_cast<int>(ci) * glyphAdvance;
            for (int row = 0; row < 7; ++row) {
                const std::uint8_t bits = glyph[static_cast<std::size_t>(row)];
                for (int col = 0; col < 5; ++col) {
                    if ((bits & (1u << (4 - col))) == 0) continue;
                    // Drop shadow
                    for (int sy = 0; sy < scale; ++sy) {
                        for (int sx = 0; sx < scale; ++sx) {
                            blendPixel(
                                bmp.rgbaPixels, imgW, imgH,
                                gx + col * scale + sx + std::max(1, scale / 2),
                                startY + row * scale + sy + std::max(1, scale / 2),
                                0, 0, 0, 230
                            );
                        }
                    }
                    // Bright crisp white foreground
                    for (int sy = 0; sy < scale; ++sy) {
                        for (int sx = 0; sx < scale; ++sx) {
                            blendPixel(
                                bmp.rgbaPixels, imgW, imgH,
                                gx + col * scale + sx,
                                startY + row * scale + sy,
                                250, 250, 252, 255
                            );
                        }
                    }
                }
            }
        }
    }

    return bmp;
}

} // namespace movieblast::subtitles
