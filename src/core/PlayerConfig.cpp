#include "core/PlayerConfig.hpp"

#include <kitfs/Uri.hpp>

#include <algorithm>
#include <fstream>
#include <sstream>

namespace movieblast::core {
namespace {

std::string escapeField(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    for (unsigned char ch : input) {
        if (ch == '%' || ch == '|' || ch == '\n' || ch == '\r') {
            static constexpr char kHex[] = "0123456789ABCDEF";
            out.push_back('%');
            out.push_back(kHex[(ch >> 4) & 0xFu]);
            out.push_back(kHex[ch & 0xFu]);
        } else {
            out.push_back(static_cast<char>(ch));
        }
    }
    return out;
}

int hexVal(char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

std::string unescapeField(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    for (std::size_t i = 0; i < input.size(); ++i) {
        if (input[i] == '%' && i + 2 < input.size()) {
            const int hi = hexVal(input[i + 1]);
            const int lo = hexVal(input[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
        }
        out.push_back(input[i]);
    }
    return out;
}

std::vector<std::string> splitBy(std::string_view s, char delim) {
    std::vector<std::string> parts;
    std::size_t start = 0;
    while (start <= s.size()) {
        const auto pos = s.find(delim, start);
        if (pos == std::string_view::npos) {
            parts.emplace_back(s.substr(start));
            break;
        }
        parts.emplace_back(s.substr(start, pos - start));
        start = pos + 1;
    }
    return parts;
}

const char* subtitleKindToStr(SavedSubtitleKind kind) noexcept {
    switch (kind) {
        case SavedSubtitleKind::External: return "ext";
        case SavedSubtitleKind::Embedded: return "emb";
        default: return "";
    }
}

SavedSubtitleKind subtitleKindFromStr(std::string_view s) noexcept {
    if (s == "ext") return SavedSubtitleKind::External;
    if (s == "emb") return SavedSubtitleKind::Embedded;
    return SavedSubtitleKind::Unset;
}

} // namespace

std::string_view layoutPreferenceKey(LayoutPreference pref) noexcept {
    switch (pref) {
    case LayoutPreference::Tv: return "tv";
    case LayoutPreference::Phone: return "phone";
    default: return "auto";
    }
}

std::string_view layoutPreferenceDisplayName(LayoutPreference pref) noexcept {
    switch (pref) {
    case LayoutPreference::Tv: return "TV (10-Foot)";
    case LayoutPreference::Phone: return "Phone (Touch)";
    default: return "Auto (TV / Phone)";
    }
}

LayoutPreference layoutPreferenceFromKey(std::string_view key) noexcept {
    if (key == "tv") return LayoutPreference::Tv;
    if (key == "phone" || key == "mobile") return LayoutPreference::Phone;
    return LayoutPreference::Auto;
}

PlayerConfig::PlayerConfig(std::filesystem::path dataDir) : dataDir_(std::move(dataDir)) {
}

std::string PlayerConfig::canonicalMediaKey(const std::string& resourceUri) {
    if (resourceUri.empty()) return {};
    if (auto parsed = kitfs::Uri::parse(resourceUri); parsed.ok()) {
        return parsed->withoutCredentials().toString(false);
    }
    return resourceUri;
}

bool PlayerConfig::upsertMount(kitfs::MountConfig mount, std::string* errorOut) {
    if (mount.id.empty()) {
        if (errorOut) *errorOut = "Mount ID cannot be empty.";
        return false;
    }
    auto parsed = kitfs::Uri::parse(mount.rootUri);
    if (!parsed) {
        if (errorOut) *errorOut = parsed.error().message;
        return false;
    }
    mount.rootUri = parsed->withoutCredentials().toString(false);
    if (mount.label.empty()) {
        mount.label = mount.id;
    }
    mount.defaultCredentials.reset();

    for (auto& existing : customMounts_) {
        if (existing.id == mount.id) {
            existing = std::move(mount);
            return true;
        }
    }
    customMounts_.push_back(std::move(mount));
    return true;
}

bool PlayerConfig::removeMount(std::string_view id) {
    const auto before = customMounts_.size();
    customMounts_.erase(
        std::remove_if(
            customMounts_.begin(),
            customMounts_.end(),
            [id](const kitfs::MountConfig& m) { return m.id == id; }
        ),
        customMounts_.end()
    );
    return customMounts_.size() != before;
}

void PlayerConfig::applyMountsTo(kitfs::FileSystem& fs) const {
    for (const auto& mount : customMounts_) {
        (void)fs.addMount(mount);
    }
}

void PlayerConfig::setDefaultSubtitleEncoding(std::string encodingKey) {
    defaultSubEncoding_ = encodingKey.empty() ? "auto" : std::move(encodingKey);
}

void PlayerConfig::setDefaultFilenameEncoding(std::string encodingKey) {
    defaultFilenameEncoding_ = encodingKey.empty()
        ? "auto"
        : std::string(kitfs::textEncodingKey(kitfs::textEncodingFromKey(encodingKey)));
}

void PlayerConfig::setLayoutPreference(LayoutPreference pref) {
    layoutPref_ = pref;
}

void PlayerConfig::setResumePositionMs(const std::string& resourceUri, std::int64_t positionMs) {
    const std::string key = canonicalMediaKey(resourceUri);
    if (key.empty()) {
        return;
    }
    if (positionMs < 5000) {
        resumePositions_.erase(key);
    } else {
        resumePositions_[key] = positionMs;
    }
}

std::optional<std::int64_t> PlayerConfig::resumePositionMs(const std::string& resourceUri) const {
    const std::string key = canonicalMediaKey(resourceUri);
    const auto it = resumePositions_.find(key);
    if (it == resumePositions_.end()) {
        return std::nullopt;
    }
    return it->second;
}

void PlayerConfig::clearResumePosition(const std::string& resourceUri) {
    resumePositions_.erase(canonicalMediaKey(resourceUri));
}

void PlayerConfig::setMoviePrefs(const std::string& resourceUri, MovieMediaPrefs prefs) {
    const std::string key = canonicalMediaKey(resourceUri);
    if (key.empty()) return;
    if (!prefs.externalSubtitleUri.empty()) {
        prefs.externalSubtitleUri = canonicalMediaKey(prefs.externalSubtitleUri);
    }
    if (prefs.empty()) {
        moviePrefs_.erase(key);
    } else {
        moviePrefs_[key] = std::move(prefs);
    }
}

std::optional<MovieMediaPrefs> PlayerConfig::moviePrefs(const std::string& resourceUri) const {
    const std::string key = canonicalMediaKey(resourceUri);
    const auto it = moviePrefs_.find(key);
    if (it == moviePrefs_.end()) {
        return std::nullopt;
    }
    return it->second;
}

void PlayerConfig::clearMoviePrefs(const std::string& resourceUri) {
    moviePrefs_.erase(canonicalMediaKey(resourceUri));
}

bool PlayerConfig::save(std::string* errorOut) const {
    std::error_code ec;
    std::filesystem::create_directories(dataDir_, ec);
    if (ec) {
        if (errorOut) *errorOut = ec.message();
        return false;
    }

    std::ostringstream out;
    out << "MOVIEBLAST_CFG_V1\n";
    out << "SUBENC|" << escapeField(defaultSubEncoding_) << '\n';
    out << "FSENC|" << escapeField(defaultFilenameEncoding_) << '\n';
    out << "LAYOUT|" << layoutPreferenceKey(layoutPref_) << '\n';
    out << "REMOTESEEK|" << remoteSeekModeKey(remoteSeekMode_) << '\n';

    for (const auto& m : customMounts_) {
        out << "MOUNT|"
            << escapeField(m.id) << '|'
            << escapeField(m.label) << '|'
            << escapeField(m.rootUri) << '|'
            << (m.requiresCredentials ? "1" : "0") << '|'
            << (m.readOnly ? "1" : "0") << '|'
            << (m.filenameEncoding.has_value() ? escapeField(kitfs::textEncodingKey(*m.filenameEncoding)) : "") << '\n';
    }

    for (const auto& [uri, pos] : resumePositions_) {
        out << "RESUME|" << escapeField(uri) << '|' << pos << '\n';
    }

    for (const auto& [uri, prefs] : moviePrefs_) {
        if (prefs.empty()) continue;
        out << "MEDIA|"
            << escapeField(uri) << '|'
            << (prefs.audioTrackId.has_value() ? std::to_string(*prefs.audioTrackId) : "") << '|'
            << (prefs.showSubtitles.has_value() ? (*prefs.showSubtitles ? "1" : "0") : "") << '|'
            << subtitleKindToStr(prefs.subtitleKind) << '|'
            << escapeField(prefs.externalSubtitleUri) << '|'
            << (prefs.embeddedSubtitleTrackId >= 0 ? std::to_string(prefs.embeddedSubtitleTrackId) : "") << '|'
            << (prefs.subtitleEncoding.has_value() ? escapeField(*prefs.subtitleEncoding) : "") << '|'
            << (prefs.playbackMode.has_value() ? playbackModeKey(*prefs.playbackMode) : "") << '\n';
    }

    const auto target = dataDir_ / "movieblast.cfg";
    const auto tmp = dataDir_ / "movieblast.cfg.tmp";
    {
        std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
        if (!ofs) {
            if (errorOut) *errorOut = "Could not open temp config file for writing.";
            return false;
        }
        const std::string data = out.str();
        ofs.write(data.data(), static_cast<std::streamsize>(data.size()));
        ofs.flush();
        if (!ofs) {
            if (errorOut) *errorOut = "Failed writing temp config file.";
            return false;
        }
    }
    std::filesystem::rename(tmp, target, ec);
    if (ec) {
        if (errorOut) *errorOut = ec.message();
        return false;
    }
    return true;
}

bool PlayerConfig::load(std::string* errorOut) {
    const auto target = dataDir_ / "movieblast.cfg";
    std::error_code ec;
    if (!std::filesystem::exists(target, ec)) {
        customMounts_.clear();
        resumePositions_.clear();
        moviePrefs_.clear();
        defaultSubEncoding_ = "auto";
        defaultFilenameEncoding_ = "auto";
        layoutPref_ = LayoutPreference::Auto;
        remoteSeekMode_ = RemoteSeekMode::Cec;
        return true;
    }

    std::ifstream ifs(target, std::ios::binary);
    if (!ifs) {
        if (errorOut) *errorOut = "Failed to open config file.";
        return false;
    }
    std::ostringstream ss;
    ss << ifs.rdbuf();
    std::istringstream in(ss.str());
    std::string line;
    if (!std::getline(in, line) || line != "MOVIEBLAST_CFG_V1") {
        if (errorOut) *errorOut = "Unsupported MovieBlast config version.";
        return false;
    }

    customMounts_.clear();
    resumePositions_.clear();
    moviePrefs_.clear();
    defaultSubEncoding_ = "auto";
    defaultFilenameEncoding_ = "auto";
    layoutPref_ = LayoutPreference::Auto;
    remoteSeekMode_ = RemoteSeekMode::Cec;

    while (std::getline(in, line)) {
        if (line.empty()) continue;
        const auto cols = splitBy(line, '|');
        if (cols.empty()) continue;
        if (cols[0] == "SUBENC" && cols.size() >= 2) {
            setDefaultSubtitleEncoding(unescapeField(cols[1]));
        } else if (cols[0] == "FSENC" && cols.size() >= 2) {
            setDefaultFilenameEncoding(unescapeField(cols[1]));
        } else if (cols[0] == "LAYOUT" && cols.size() >= 2) {
            setLayoutPreference(layoutPreferenceFromKey(unescapeField(cols[1])));
        } else if (cols[0] == "REMOTESEEK" && cols.size() >= 2) {
            setRemoteSeekMode(remoteSeekModeFromKey(cols[1]));
        } else if (cols[0] == "MOUNT" && cols.size() >= 6) {
            kitfs::MountConfig m;
            m.id = unescapeField(cols[1]);
            m.label = unescapeField(cols[2]);
            m.rootUri = unescapeField(cols[3]);
            m.requiresCredentials = (cols[4] == "1");
            m.readOnly = (cols[5] == "1");
            if (cols.size() >= 7 && !cols[6].empty()) {
                m.filenameEncoding = kitfs::textEncodingFromKey(unescapeField(cols[6]));
            }
            (void)upsertMount(std::move(m));
        } else if (cols[0] == "RESUME" && cols.size() >= 3) {
            try {
                const std::int64_t pos = std::stoll(cols[2]);
                setResumePositionMs(unescapeField(cols[1]), pos);
            } catch (...) {
            }
        } else if (cols[0] == "MEDIA" && cols.size() >= 8) {
            const std::string uri = unescapeField(cols[1]);
            MovieMediaPrefs prefs;
            if (!cols[2].empty()) {
                try { prefs.audioTrackId = std::stoi(cols[2]); } catch (...) {}
            }
            if (cols[3] == "1") prefs.showSubtitles = true;
            else if (cols[3] == "0") prefs.showSubtitles = false;
            prefs.subtitleKind = subtitleKindFromStr(cols[4]);
            prefs.externalSubtitleUri = unescapeField(cols[5]);
            if (!cols[6].empty()) {
                try { prefs.embeddedSubtitleTrackId = std::stoi(cols[6]); } catch (...) {}
            }
            if (!cols[7].empty()) {
                prefs.subtitleEncoding = unescapeField(cols[7]);
            }
            if (cols.size() >= 9 && !cols[8].empty()) {
                prefs.playbackMode = playbackModeFromKey(cols[8]);
            }
            setMoviePrefs(uri, std::move(prefs));
        }
    }
    return true;
}

} // namespace movieblast::core
