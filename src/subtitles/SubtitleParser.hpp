#pragma once

#include "subtitles/CharsetConverter.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace movieblast::subtitles {

enum class SubtitleFormat : std::uint8_t {
    Unknown = 0,
    Srt,
    MicroDvdSub,
    SubViewerSub,
};

struct SubtitleCue {
    std::int64_t startMs { 0 };
    std::int64_t endMs { 0 };
    std::string textUtf8;
};

struct SubtitleTrack {
    std::string label;
    std::string sourceUri;
    SubtitleFormat format { SubtitleFormat::Unknown };
    SubtitleEncoding requestedEncoding { SubtitleEncoding::Auto };
    SubtitleEncoding resolvedEncoding { SubtitleEncoding::Utf8 };
    double frameRateFps { 23.976 };
    std::vector<std::uint8_t> rawBytes;
    std::vector<SubtitleCue> cues;

    bool empty() const noexcept { return cues.empty(); }

    // Fast lookup of all active cue text(s) at `timeMs` (joined with '\n' if overlapping).
    std::string textAtMs(std::int64_t timeMs) const;

    // Instantly re-decodes & re-parses from cached `rawBytes` when switching locale encoding!
    bool reloadWithEncoding(SubtitleEncoding newEncoding, SubtitleEncoding fallbackLegacy = SubtitleEncoding::Cp1253);
};

// Parses raw SRT or SUB (MicroDVD `{start}{end}` or SubViewer `HH:MM:SS.cc`) bytes into a
// SubtitleTrack with UTF-8 cues. Retains `rawBytes` for zero-latency live encoding switching.
SubtitleTrack parseSubtitleBytes(
    std::span<const std::uint8_t> rawBytes,
    std::string_view label,
    std::string_view sourceUri = {},
    SubtitleEncoding encoding = SubtitleEncoding::Auto,
    double defaultFps = 23.976,
    SubtitleEncoding fallbackLegacy = SubtitleEncoding::Cp1253
);

// Helper to check if a filename is a supported external subtitle (.srt or .sub).
bool isSupportedSubtitleFilename(std::string_view filename) noexcept;

} // namespace movieblast::subtitles
