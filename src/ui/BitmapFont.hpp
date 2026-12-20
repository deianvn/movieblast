#pragma once

#include <kit2d/core/Graphics.hpp>

#include <cstdint>
#include <string_view>

namespace movieblast::ui {

class BitmapFont {
public:
    static int measureWidth(std::string_view text, int scale) noexcept;

    static void drawText(
        kit2d::Graphics& graphics,
        std::string_view text,
        int x,
        int y,
        int scale,
        std::uint8_t r,
        std::uint8_t g,
        std::uint8_t b,
        std::uint8_t a = 255
    );

    static void drawTextCentered(
        kit2d::Graphics& graphics,
        std::string_view text,
        int centerX,
        int y,
        int scale,
        std::uint8_t r,
        std::uint8_t g,
        std::uint8_t b,
        std::uint8_t a = 255
    );
};

} // namespace movieblast::ui
