#include "TestHarness.hpp"

#include "subtitles/CharsetConverter.hpp"
#include "subtitles/SubtitleParser.hpp"

#include <string>
#include <vector>

namespace {

using namespace movieblast::subtitles;

std::vector<std::uint8_t> toBytes(std::string_view s) {
    return std::vector<std::uint8_t>(
        reinterpret_cast<const std::uint8_t*>(s.data()),
        reinterpret_cast<const std::uint8_t*>(s.data() + s.size())
    );
}

void testCp1253GreekAndIso8859_7Srt() {
    // "Καλημέρα κόσμε!" encoded in Windows-1253 (CP1253):
    // Κ=CA α=E1 λ=EB η=E7 μ=EC έ=DD ρ=F1 α=E1 ' '=20 κ=EA ό=FC σ=F3 μ=EC ε=E5 !=21
    std::vector<std::uint8_t> srt = toBytes("1\r\n00:00:01,000 --> 00:00:04,500\r\n<i>");
    const std::uint8_t greekBytes[] = {
        0xCA, 0xE1, 0xEB, 0xE7, 0xEC, 0xDD, 0xF1, 0xE1, 0x20,
        0xEA, 0xFC, 0xF3, 0xEC, 0xE5, 0x21
    };
    srt.insert(srt.end(), std::begin(greekBytes), std::end(greekBytes));
    const auto tail = toBytes("</i>\r\n\r\n");
    srt.insert(srt.end(), tail.begin(), tail.end());

    // Auto-detect via filename hint ".el.srt"
    auto track = parseSubtitleBytes(srt, "Movie.el.srt", "smb://nas/Movie.el.srt", SubtitleEncoding::Auto);
    MB_REQUIRE(track.format == SubtitleFormat::Srt, "Parsed as SRT");
    MB_REQUIRE(track.resolvedEncoding == SubtitleEncoding::Cp1253, "Auto-detected CP1253 Greek");
    MB_REQUIRE(track.cues.size() == 1, "1 cue parsed");
    MB_REQUIRE(track.textAtMs(2000) == "Καλημέρα κόσμε!", "Exact UTF-8 Greek text from CP1253");
    MB_REQUIRE(track.textAtMs(500).empty() && track.textAtMs(5000).empty(), "Empty outside cue interval");

    // Live reload with ISO-8859-7 produces identical Greek letters
    MB_REQUIRE(track.reloadWithEncoding(SubtitleEncoding::Iso8859_7), "Live reload with ISO-8859-7");
    MB_REQUIRE(track.textAtMs(2000) == "Καλημέρα κόσμε!", "Exact UTF-8 Greek text from ISO-8859-7");
}

void testCp1251CyrillicAndUtf16Bom() {
    // "Привет!" in CP1251: П=CF р=F0 и=E8 в=E2 е=E5 т=F2 !=21
    std::vector<std::uint8_t> ru = toBytes("1\n00:00:05,000 --> 00:00:08,000\n");
    const std::uint8_t cyr[] = { 0xCF, 0xF0, 0xE8, 0xE2, 0xE5, 0xF2, 0x21 };
    ru.insert(ru.end(), std::begin(cyr), std::end(cyr));
    ru.push_back('\n');

    auto track = parseSubtitleBytes(ru, "Film.ru.srt", {}, SubtitleEncoding::Auto);
    MB_REQUIRE(track.resolvedEncoding == SubtitleEncoding::Cp1251, "Detected CP1251 from .ru.srt");
    MB_REQUIRE(track.textAtMs(6000) == "Привет!", "Exact UTF-8 Cyrillic text");

    // Switch live to CP1253 then back to CP1251 (proves rawBytes retained for live switching!)
    track.reloadWithEncoding(SubtitleEncoding::Cp1253);
    MB_REQUIRE(track.textAtMs(6000) != "Привет!", "Switched away from CP1251");
    track.reloadWithEncoding(SubtitleEncoding::Cp1251);
    MB_REQUIRE(track.textAtMs(6000) == "Привет!", "Switched back cleanly to CP1251");

    // UTF-16LE with BOM containing Greek "Γεια!"
    const std::u16string u16 = u"1\n00:00:01,000 --> 00:00:03,000\nΓεια!\n";
    std::vector<std::uint8_t> utf16Bytes { 0xFF, 0xFE };
    for (char16_t ch : u16) {
        utf16Bytes.push_back(static_cast<std::uint8_t>(ch & 0xFFu));
        utf16Bytes.push_back(static_cast<std::uint8_t>((ch >> 8) & 0xFFu));
    }
    auto u16Track = parseSubtitleBytes(utf16Bytes, "Film.srt", {}, SubtitleEncoding::Auto);
    MB_REQUIRE(u16Track.resolvedEncoding == SubtitleEncoding::Utf16Le, "Detected UTF-16 LE BOM");
    MB_REQUIRE(u16Track.textAtMs(1500) == "Γεια!", "Decoded UTF-16 LE Greek cleanly");
}

void testMicroDvdAndSubViewerSubFormats() {
    // MicroDVD .sub with FPS header {1}{1}25.000 and CP1253 Greek "Ένα|Δύο"
    std::vector<std::uint8_t> micro = toBytes("{1}{1}25.000\r\n{25}{100}");
    // Έ=B8 ν=ED α=E1 |=7C Δ=C4 ύ=FD ο=EF
    const std::uint8_t microGreek[] = { 0xB8, 0xED, 0xE1, 0x7C, 0xC4, 0xFD, 0xEF, '\r', '\n' };
    micro.insert(micro.end(), std::begin(microGreek), std::end(microGreek));

    auto mTrack = parseSubtitleBytes(micro, "Movie.gr.sub", {}, SubtitleEncoding::Auto, 23.976);
    MB_REQUIRE(mTrack.format == SubtitleFormat::MicroDvdSub, "Detected MicroDVD .sub");
    MB_REQUIRE(mTrack.frameRateFps == 25.0, "Respected {1}{1}25.000 FPS header");
    MB_REQUIRE(mTrack.cues.size() == 1, "1 MicroDVD cue");
    MB_REQUIRE(mTrack.cues[0].startMs == 1000 && mTrack.cues[0].endMs == 4000, "25..100 @ 25fps == 1s..4s");
    MB_REQUIRE(mTrack.textAtMs(2500) == "Ένα\nΔύο", "MicroDVD pipe split + CP1253 Greek");

    // SubViewer .sub
    const std::string subViewer =
        "[INFORMATION]\n[TITLE]Demo\n[END INFORMATION]\n[SUBTITLE]\n"
        "00:00:02.50,00:00:05.00\nFirst line[br]Second line\n\n";
    auto svTrack = parseSubtitleBytes(toBytes(subViewer), "Demo.sub", {}, SubtitleEncoding::Utf8);
    MB_REQUIRE(svTrack.format == SubtitleFormat::SubViewerSub, "Detected SubViewer .sub");
    MB_REQUIRE(svTrack.textAtMs(3000) == "First line\nSecond line", "SubViewer [br] split cleanly");
}

void runAll() {
    testCp1253GreekAndIso8859_7Srt();
    testCp1251CyrillicAndUtf16Bom();
    testMicroDvdAndSubViewerSubFormats();
}

} // namespace

int main() {
    return movieblast::test::runTestSuite("SubtitleTests", &runAll);
}
