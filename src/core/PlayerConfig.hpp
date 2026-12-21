#pragma once

#include "core/PlaybackMode.hpp"
#include "core/RemoteSeekMode.hpp"

#include <kitfs/FileSystem.hpp>
#include <kitfs/Types.hpp>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace movieblast::core {

enum class LayoutPreference : std::uint8_t {
    Auto = 0, // TV layout on TVs/landscape desktop; Phone layout on phones/portrait/touch
    Tv,       // Force 10-foot TV layout (KitFS Actions Rail + remote controls)
    Phone,    // Force Phone touch layout (KitFS Mobile Browser + tap left/right seek)
};

std::string_view layoutPreferenceKey(LayoutPreference pref) noexcept;
std::string_view layoutPreferenceDisplayName(LayoutPreference pref) noexcept;
LayoutPreference layoutPreferenceFromKey(std::string_view key) noexcept;

enum class SavedSubtitleKind : std::uint8_t {
    Unset = 0,
    External,
    Embedded,
};

// Per-file audio stream and subtitle preferences (never applied globally across other movies).
struct MovieMediaPrefs {
    std::optional<int> audioTrackId;
    std::optional<bool> showSubtitles;
    SavedSubtitleKind subtitleKind { SavedSubtitleKind::Unset };
    std::string externalSubtitleUri;
    int embeddedSubtitleTrackId { -1 };
    std::optional<std::string> subtitleEncoding;
    std::optional<PlaybackMode> playbackMode;

    bool empty() const noexcept {
        return !audioTrackId.has_value() &&
            !showSubtitles.has_value() &&
            subtitleKind == SavedSubtitleKind::Unset &&
            !subtitleEncoding.has_value() && !playbackMode.has_value();
    }
};

// Persists user-registered KitFS sources (SMB, WebDAVS, FTP, Local), fallback default subtitle
// encoding, per-video resume positions, and per-video audio & subtitle preferences.
class PlayerConfig {
public:
    explicit PlayerConfig(std::filesystem::path dataDir);

    const std::filesystem::path& dataDir() const noexcept { return dataDir_; }
    std::filesystem::path thumbCacheDir() const { return dataDir_ / "thumbs"; }
    std::filesystem::path credentialsVaultPath() const { return dataDir_ / "credentials.vault"; }
    std::filesystem::path favouritesPath() const { return dataDir_ / "favourites.cfg"; }

    bool upsertMount(kitfs::MountConfig mount, std::string* errorOut = nullptr);
    bool removeMount(std::string_view id);
    const std::vector<kitfs::MountConfig>& customMounts() const noexcept { return customMounts_; }
    void applyMountsTo(kitfs::FileSystem& fs) const;

    void setDefaultSubtitleEncoding(std::string encodingKey);
    const std::string& defaultSubtitleEncoding() const noexcept { return defaultSubEncoding_; }

    void setDefaultFilenameEncoding(std::string encodingKey);
    const std::string& defaultFilenameEncoding() const noexcept { return defaultFilenameEncoding_; }

    void setLayoutPreference(LayoutPreference pref);
    LayoutPreference layoutPreference() const noexcept { return layoutPref_; }
    void setRemoteSeekMode(RemoteSeekMode mode) noexcept { remoteSeekMode_ = mode; }
    RemoteSeekMode remoteSeekMode() const noexcept { return remoteSeekMode_; }

    void setResumePositionMs(const std::string& resourceUri, std::int64_t positionMs);
    std::optional<std::int64_t> resumePositionMs(const std::string& resourceUri) const;
    void clearResumePosition(const std::string& resourceUri);

    void setMoviePrefs(const std::string& resourceUri, MovieMediaPrefs prefs);
    std::optional<MovieMediaPrefs> moviePrefs(const std::string& resourceUri) const;
    void clearMoviePrefs(const std::string& resourceUri);

    bool save(std::string* errorOut = nullptr) const;
    bool load(std::string* errorOut = nullptr);

private:
    static std::string canonicalMediaKey(const std::string& resourceUri);

    std::filesystem::path dataDir_;
    std::vector<kitfs::MountConfig> customMounts_;
    std::string defaultSubEncoding_ { "auto" };
    std::string defaultFilenameEncoding_ { "auto" };
    LayoutPreference layoutPref_ { LayoutPreference::Auto };
    RemoteSeekMode remoteSeekMode_ { RemoteSeekMode::Cec };
    std::unordered_map<std::string, std::int64_t> resumePositions_;
    std::unordered_map<std::string, MovieMediaPrefs> moviePrefs_;
};

} // namespace movieblast::core
