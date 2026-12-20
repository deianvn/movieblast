#include "subtitles/SubtitleParser.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <sstream>

namespace movieblast::subtitles {
namespace {

std::string trim(std::string_view sv) {
    std::size_t a = 0;
    while (a < sv.size() && std::isspace(static_cast<unsigned char>(sv[a]))) ++a;
    std::size_t b = sv.size();
    while (b > a && std::isspace(static_cast<unsigned char>(sv[b - 1]))) --b;
    return std::string(sv.substr(a, b - a));
}

// Removes basic SRT/ASS formatting tags (<i>, <b>, <font ...>, {\an8}, {y:i}) cleanly.
std::string stripFormattingTags(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    std::size_t i = 0;
    while (i < input.size()) {
        if (input[i] == '<') {
            const auto close = input.find('>', i + 1);
            if (close != std::string_view::npos && close - i <= 48) {
                i = close + 1;
                continue;
            }
        } else if (input[i] == '{' && i + 1 < input.size() &&
                   (input[i + 1] == '\\' || input[i + 1] == 'y' || input[i + 1] == 'Y' ||
                    input[i + 1] == 'c' || input[i + 1] == 'C' || input[i + 1] == 'f' ||
                    input[i + 1] == 'F' || input[i + 1] == 's' || input[i + 1] == 'S')) {
            const auto close = input.find('}', i + 1);
            if (close != std::string_view::npos && close - i <= 48) {
                i = close + 1;
                continue;
            }
        }
        out.push_back(input[i]);
        ++i;
    }
    return trim(out);
}

bool parseTimeHmsMs(std::string_view token, std::int64_t& outMs) noexcept {
    // Supports HH:MM:SS,mmm | HH:MM:SS.mmm | HH:MM:SS.cc | H:MM:SS,mmm
    const std::string t = trim(token);
    if (t.size() < 7) return false;

    const auto c1 = t.find(':');
    if (c1 == std::string::npos) return false;
    const auto c2 = t.find(':', c1 + 1);
    if (c2 == std::string::npos) return false;

    std::size_t fracPos = t.find(',', c2 + 1);
    if (fracPos == std::string::npos) {
        fracPos = t.find('.', c2 + 1);
    }

    try {
        const std::int64_t h = std::stoll(t.substr(0, c1));
        const std::int64_t m = std::stoll(t.substr(c1 + 1, c2 - c1 - 1));
        const std::int64_t s = std::stoll(
            fracPos == std::string::npos ? t.substr(c2 + 1) : t.substr(c2 + 1, fracPos - c2 - 1)
        );
        std::int64_t ms = 0;
        if (fracPos != std::string::npos && fracPos + 1 < t.size()) {
            std::string frac = t.substr(fracPos + 1);
            // Strip any trailing non-digits (e.g. SRT coordinates "X1:...")
            std::size_t digits = 0;
            while (digits < frac.size() && std::isdigit(static_cast<unsigned char>(frac[digits]))) {
                ++digits;
            }
            frac.resize(digits);
            if (frac.size() == 1) ms = std::stoll(frac) * 100;
            else if (frac.size() == 2) ms = std::stoll(frac) * 10;
            else if (frac.size() >= 3) ms = std::stoll(frac.substr(0, 3));
        }
        if (h < 0 || m < 0 || s < 0 || ms < 0) return false;
        outMs = ((h * 3600 + m * 60 + s) * 1000) + ms;
        return true;
    } catch (...) {
        return false;
    }
}

std::vector<SubtitleCue> parseSrtText(const std::string& utf8Text) {
    std::vector<SubtitleCue> cues;
    std::istringstream in(utf8Text);
    std::string line;

    while (std::getline(in, line)) {
        const auto arrow = line.find("-->");
        if (arrow == std::string::npos) {
            continue;
        }
        std::int64_t startMs = 0;
        std::int64_t endMs = 0;
        const std::string left = trim(std::string_view(line).substr(0, arrow));
        std::string right = trim(std::string_view(line).substr(arrow + 3));
        // Trim any extra positioning metadata after the end timestamp
        if (const auto sp = right.find_first_of(" \t"); sp != std::string::npos) {
            right.resize(sp);
        }
        if (!parseTimeHmsMs(left, startMs) || !parseTimeHmsMs(right, endMs)) {
            continue;
        }
        if (endMs <= startMs) {
            endMs = startMs + 1500;
        }

        std::string body;
        std::string textLine;
        while (std::getline(in, textLine)) {
            const std::string trimmed = trim(textLine);
            if (trimmed.empty()) {
                break;
            }
            if (!body.empty()) body.push_back('\n');
            body += trimmed;
        }
        body = stripFormattingTags(body);
        if (!body.empty()) {
            cues.push_back({ startMs, endMs, std::move(body) });
        }
    }
    return cues;
}

std::vector<SubtitleCue> parseMicroDvdText(const std::string& utf8Text, double& fpsInOut) {
    std::vector<SubtitleCue> cues;
    std::istringstream in(utf8Text);
    std::string line;
    double fps = (fpsInOut > 1.0 && fpsInOut < 240.0) ? fpsInOut : 23.976;

    while (std::getline(in, line)) {
        const std::string t = trim(line);
        if (t.size() < 6 || t.front() != '{') continue;
        const auto close1 = t.find('}', 1);
        if (close1 == std::string::npos || close1 + 1 >= t.size() || t[close1 + 1] != '{') continue;
        const auto close2 = t.find('}', close1 + 2);
        if (close2 == std::string::npos) continue;

        std::int64_t startFrame = 0;
        std::int64_t endFrame = 0;
        try {
            startFrame = std::stoll(t.substr(1, close1 - 1));
            endFrame = std::stoll(t.substr(close1 + 2, close2 - close1 - 2));
        } catch (...) {
            continue;
        }

        std::string body = trim(std::string_view(t).substr(close2 + 1));
        if (body.empty()) continue;

        // Standard MicroDVD FPS header cue: {1}{1}25.000 or {1}{1}23.976
        if (startFrame <= 1 && endFrame <= 1 && cues.empty()) {
            char* endPtr = nullptr;
            const double hinted = std::strtod(body.c_str(), &endPtr);
            if (endPtr && *endPtr == '\0' && hinted >= 10.0 && hinted <= 120.0) {
                fps = hinted;
                fpsInOut = fps;
                continue;
            }
        }

        // Convert MicroDVD '|' line breaks to '\n'
        std::replace(body.begin(), body.end(), '|', '\n');
        body = stripFormattingTags(body);
        if (body.empty()) continue;

        const std::int64_t startMs = static_cast<std::int64_t>(std::llround((static_cast<double>(startFrame) * 1000.0) / fps));
        std::int64_t endMs = static_cast<std::int64_t>(std::llround((static_cast<double>(endFrame) * 1000.0) / fps));
        if (endMs <= startMs) {
            endMs = startMs + 2000;
        }
        cues.push_back({ startMs, endMs, std::move(body) });
    }
    return cues;
}

std::vector<SubtitleCue> parseSubViewerText(const std::string& utf8Text) {
    std::vector<SubtitleCue> cues;
    std::istringstream in(utf8Text);
    std::string line;

    while (std::getline(in, line)) {
        const std::string t = trim(line);
        if (t.empty() || t.front() == '[') continue;
        const auto comma = t.find(',');
        if (comma == std::string::npos) continue;

        std::int64_t startMs = 0;
        std::int64_t endMs = 0;
        if (!parseTimeHmsMs(std::string_view(t).substr(0, comma), startMs) ||
            !parseTimeHmsMs(std::string_view(t).substr(comma + 1), endMs)) {
            continue;
        }
        if (endMs <= startMs) {
            endMs = startMs + 1500;
        }

        std::string body;
        std::string textLine;
        while (std::getline(in, textLine)) {
            const std::string tl = trim(textLine);
            if (tl.empty()) break;
            if (!body.empty()) body.push_back('\n');
            body += tl;
        }

        // Replace SubViewer [br] line breaks with '\n'
        for (std::string marker : { "[br]", "[BR]", "[Br]" }) {
            std::size_t pos = 0;
            while ((pos = body.find(marker, pos)) != std::string::npos) {
                body.replace(pos, marker.size(), "\n");
                pos += 1;
            }
        }
        body = stripFormattingTags(body);
        if (!body.empty()) {
            cues.push_back({ startMs, endMs, std::move(body) });
        }
    }
    return cues;
}

void parseIntoTrack(SubtitleTrack& track, SubtitleEncoding fallbackLegacy) {
    const std::string utf8 = decodeToUtf8(
        track.rawBytes,
        track.requestedEncoding,
        track.label.empty() ? track.sourceUri : track.label,
        fallbackLegacy,
        &track.resolvedEncoding
    );

    track.cues.clear();
    track.format = SubtitleFormat::Unknown;

    // 1. Try SRT ("-->")
    if (utf8.find("-->") != std::string::npos) {
        track.cues = parseSrtText(utf8);
        if (!track.cues.empty()) {
            track.format = SubtitleFormat::Srt;
        }
    }

    // 2. Try MicroDVD .sub ("{frame}{frame}...")
    if (track.cues.empty()) {
        double fps = track.frameRateFps;
        auto micro = parseMicroDvdText(utf8, fps);
        if (!micro.empty()) {
            track.frameRateFps = fps;
            track.cues = std::move(micro);
            track.format = SubtitleFormat::MicroDvdSub;
        }
    }

    // 3. Try SubViewer .sub ("HH:MM:SS.cc,HH:MM:SS.cc")
    if (track.cues.empty()) {
        auto sv = parseSubViewerText(utf8);
        if (!sv.empty()) {
            track.cues = std::move(sv);
            track.format = SubtitleFormat::SubViewerSub;
        }
    }

    std::sort(track.cues.begin(), track.cues.end(), [](const SubtitleCue& a, const SubtitleCue& b) {
        if (a.startMs != b.startMs) return a.startMs < b.startMs;
        return a.endMs < b.endMs;
    });
}

} // namespace

std::string SubtitleTrack::textAtMs(std::int64_t timeMs) const {
    if (cues.empty() || timeMs < 0) {
        return {};
    }

    // Find first cue whose startMs > timeMs; scan backwards through potentially active cues.
    auto it = std::upper_bound(
        cues.begin(),
        cues.end(),
        timeMs,
        [](std::int64_t t, const SubtitleCue& cue) { return t < cue.startMs; }
    );

    std::vector<std::string_view> active;
    for (auto cur = it; cur != cues.begin();) {
        --cur;
        if (cur->startMs <= timeMs && timeMs < cur->endMs) {
            active.push_back(cur->textUtf8);
        } else if (timeMs - cur->startMs > 30000) {
            // Reasonable cue duration bound to avoid scanning entire track backwards
            break;
        }
    }

    if (active.empty()) {
        return {};
    }
    std::reverse(active.begin(), active.end());
    std::string combined;
    for (std::size_t i = 0; i < active.size(); ++i) {
        if (i > 0) combined.push_back('\n');
        combined += active[i];
    }
    return combined;
}

bool SubtitleTrack::reloadWithEncoding(SubtitleEncoding newEncoding, SubtitleEncoding fallbackLegacy) {
    requestedEncoding = newEncoding;
    parseIntoTrack(*this, fallbackLegacy);
    return !cues.empty();
}

SubtitleTrack parseSubtitleBytes(
    std::span<const std::uint8_t> rawBytes,
    std::string_view label,
    std::string_view sourceUri,
    SubtitleEncoding encoding,
    double defaultFps,
    SubtitleEncoding fallbackLegacy
) {
    SubtitleTrack track;
    track.label = std::string(label);
    track.sourceUri = std::string(sourceUri);
    track.requestedEncoding = encoding;
    track.frameRateFps = defaultFps;
    track.rawBytes.assign(rawBytes.begin(), rawBytes.end());
    parseIntoTrack(track, fallbackLegacy);
    return track;
}

bool isSupportedSubtitleFilename(std::string_view filename) noexcept {
    const auto dot = filename.rfind('.');
    if (dot == std::string_view::npos) return false;
    std::string ext(filename.substr(dot));
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return ext == ".srt" || ext == ".sub";
}

} // namespace movieblast::subtitles
