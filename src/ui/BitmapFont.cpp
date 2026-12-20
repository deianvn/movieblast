#include "ui/BitmapFont.hpp"

#include <kitfs/ui/BitmapFont.hpp>

namespace movieblast::ui {

int BitmapFont::measureWidth(std::string_view text, int scale) noexcept {
    if (text.empty() || scale <= 0) return 0;
    const std::size_t count = kitfs::ui::countUtf8Codepoints(text);
    if (count == 0) return 0;
    return static_cast<int>(count) * 6 * scale - scale;
}

void BitmapFont::drawText(
    kit2d::Graphics& graphics,
    std::string_view text,
    int x,
    int y,
    int scale,
    std::uint8_t r,
    std::uint8_t g,
    std::uint8_t b,
    std::uint8_t a
) {
    if (text.empty() || scale <= 0) return;
    graphics.setColor(r, g, b, a);
    int cursorX = x;
    std::size_t offset = 0;
    while (offset < text.size()) {
        const char32_t cp = kitfs::ui::decodeNextUtf8(text, offset);
        if (cp != U' ' && cp != 0x00A0) {
            const auto& rows = kitfs::ui::lookupGlyph5x7(cp);
            for (int row = 0; row < 7; ++row) {
                const std::uint8_t bits = rows[static_cast<std::size_t>(row)];
                for (int col = 0; col < 5; ++col) {
                    if (bits & (1u << (4 - col))) {
                        graphics.fillRect({ cursorX + col * scale, y + row * scale, scale, scale });
                    }
                }
            }
        }
        cursorX += 6 * scale;
    }
}

void BitmapFont::drawTextCentered(
    kit2d::Graphics& graphics,
    std::string_view text,
    int centerX,
    int y,
    int scale,
    std::uint8_t r,
    std::uint8_t g,
    std::uint8_t b,
    std::uint8_t a
) {
    const int width = measureWidth(text, scale);
    drawText(graphics, text, centerX - width / 2, y, scale, r, g, b, a);
}

} // namespace movieblast::ui
