#pragma once

#include <filesystem>
#include <optional>
#include <string>

namespace movieblast::core {

// Cross-app playback handoff payload sent from FileBlast (or CLI/Android Intent) to MovieBlast.
// Allows transferring remote SMB/WebDAV/FTP credentials securely without pre-configuring
// MovieBlast beforehand, plus an optional loopback HTTP fallback URL if a protocol isn't
// natively available in MovieBlast.
struct LaunchHandoffRequest {
    std::string mediaUri;
    std::string fallbackStreamUrl;
    std::string displayTitle;
    std::string filenameEncoding;
    std::string credUsername;
    std::string credPassword;
    std::string credDomain;
    bool hasCredentials { false };
    bool saveCredentials { false };
    std::string subtitleUri;

    bool valid() const noexcept {
        return !mediaUri.empty() || !fallbackStreamUrl.empty();
    }
};

// Serializes a handoff request to an owner-only (0600 on POSIX) one-shot handoff file.
bool writeHandoffFile(
    const std::filesystem::path& path,
    const LaunchHandoffRequest& request,
    std::string* errorOut = nullptr
);

// Reads a handoff file written by writeHandoffFile() (or FileBlast) and removes it immediately
// when `deleteAfterRead` is true so credentials never remain on disk.
std::optional<LaunchHandoffRequest> readHandoffFile(
    const std::filesystem::path& path,
    bool deleteAfterRead = true,
    std::string* errorOut = nullptr
);

} // namespace movieblast::core
