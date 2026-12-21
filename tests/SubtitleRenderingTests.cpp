#include "TestHarness.hpp"
#include "subtitles/SubtitleRenderer.hpp"
#include <kit2d/text/Font.hpp>

#include <algorithm>
#include <cmath>

namespace {
void runAll() {
    kit2d::Font font(MOVIEBLAST_TEST_FONT, 38);
    for (const char32_t glyph : { U'W', U'Ж', U'Б', U'έ', U'Ω' })
        MB_REQUIRE(font.hasGlyph(glyph), "Bundled font covers Latin, Cyrillic and Greek");
    const auto text = font.renderUtf8("Smooth subtitles — Καλημέρα — Здравей", 1000);
    MB_REQUIRE(text.width > 0 && text.height > 0, "TTF renders mixed-script text");
    std::size_t edgePixels = 0;
    for (std::size_t i = 3; i < text.rgbaPixels.size(); i += 4)
        if (text.rgbaPixels[i] > 0 && text.rgbaPixels[i] < 255) ++edgePixels;
    MB_REQUIRE(edgePixels > 100, "Font contains anti-aliased edges rather than enlarged bitmap blocks");
    const auto narrow = font.renderUtf8("This long subtitle should wrap cleanly at word boundaries.", 220);
    MB_REQUIRE(narrow.width <= 220 && narrow.height > text.height, "Word wrapping uses measured font widths");
    MB_REQUIRE(font.renderUtf8("").rgbaPixels.empty(), "Empty text produces no image");
    MB_REQUIRE(!font.addFallback("/no/such/font.ttf"), "An unavailable optional fallback does not damage the primary font");
    font.setPixelSize(76);
    const auto large = font.renderUtf8("Smooth subtitles — Καλημέρα — Здравей", 2000);
    MB_REQUIRE(std::abs(large.width - text.width * 2) < 30 && large.height > text.height * 1.8,
               "Font rasterizes at double resolution with the same logical text size");

    const auto cue = movieblast::subtitles::renderSubtitleUtf8("Здравей свят!\nΚαλημέρα κόσμε!", 1100, 38);
    const auto highRes = movieblast::subtitles::renderSubtitleUtf8("Здравей свят!\nΚαλημέρα κόσμε!", 2200, 76);
    MB_REQUIRE(cue.width > 0 && cue.height > 0 && highRes.height > cue.height * 1.8,
               "Subtitle composition preserves Unicode and renders at the requested resolution");
    MB_REQUIRE(cue.rgbaPixels.size() == static_cast<std::size_t>(cue.width) * cue.height * 4,
               "Subtitle upload data is tightly packed RGBA");
    MB_REQUIRE(movieblast::subtitles::renderSubtitleUtf8("", 1100, 38).empty(), "An empty cue clears subtitles");
    movieblast::subtitles::shutdownSubtitleRenderer();
    MB_REQUIRE(!movieblast::subtitles::renderSubtitleUtf8("Reopened", 1100, 38).empty(),
               "Font cache can reopen after application reinitialization");
    movieblast::subtitles::shutdownSubtitleRenderer();
}
}

int main() { return movieblast::test::runTestSuite("SubtitleRenderingTests", runAll); }
