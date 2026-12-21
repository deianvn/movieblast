#pragma once

#include <cstdint>
#include <string_view>

namespace movieblast::core {

// These select container readers inside LibVLC, not separately bundled players.
enum class PlaybackMode : std::uint8_t { Auto = 0, Vlc, Ffmpeg };

constexpr std::string_view playbackModeKey(PlaybackMode mode) noexcept {
    switch (mode) {
    case PlaybackMode::Vlc: return "vlc";
    case PlaybackMode::Ffmpeg: return "ffmpeg";
    default: return "auto";
    }
}

constexpr PlaybackMode playbackModeFromKey(std::string_view key) noexcept {
    if (key == "vlc") return PlaybackMode::Vlc;
    if (key == "ffmpeg") return PlaybackMode::Ffmpeg;
    return PlaybackMode::Auto;
}

constexpr std::string_view playbackModeDisplayName(PlaybackMode mode) noexcept {
    switch (mode) {
    case PlaybackMode::Vlc: return "VLC";
    case PlaybackMode::Ffmpeg: return "VLC + FFmpeg";
    default: return "Auto";
    }
}

} // namespace movieblast::core
