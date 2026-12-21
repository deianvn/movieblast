#include "core/LaunchHandoff.hpp"

#include <fstream>
#include <sstream>
#include <string_view>

#if !defined(_WIN32)
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace movieblast::core {
namespace {

std::string escapeField(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    for (unsigned char ch : input) {
        if (ch == '%' || ch == '|' || ch == '\n' || ch == '\r' || ch == '\0') {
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

} // namespace

bool writeHandoffFile(
    const std::filesystem::path& path,
    const LaunchHandoffRequest& request,
    std::string* errorOut
) {
    if (!request.valid()) {
        if (errorOut) *errorOut = "Handoff request has no media URI or fallback stream URL.";
        return false;
    }

    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
        if (ec) {
            if (errorOut) *errorOut = ec.message();
            return false;
        }
    }

    std::ostringstream out;
    out << "MOVIEBLAST_HANDOFF_V1\n";
    out << "MEDIA|" << escapeField(request.mediaUri) << '\n';
    out << "FALLBACK|" << escapeField(request.fallbackStreamUrl) << '\n';
    out << "TITLE|" << escapeField(request.displayTitle) << '\n';
    out << "FSENC|" << escapeField(request.filenameEncoding) << '\n';
    out << "USER|" << escapeField(request.credUsername) << '\n';
    out << "PASS|" << escapeField(request.credPassword) << '\n';
    out << "DOMAIN|" << escapeField(request.credDomain) << '\n';
    out << "HAS_CREDS|" << (request.hasCredentials ? "1" : "0") << '\n';
    out << "SAVE_CREDS|" << (request.saveCredentials ? "1" : "0") << '\n';
    out << "SUB|" << escapeField(request.subtitleUri) << '\n';
    const std::string data = out.str();

#if !defined(_WIN32)
    const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, static_cast<mode_t>(0600));
    if (fd < 0) {
        if (errorOut) *errorOut = std::strerror(errno);
        return false;
    }
    (void)::fchmod(fd, static_cast<mode_t>(0600));

    std::size_t written = 0;
    while (written < data.size()) {
        const ssize_t n = ::write(fd, data.data() + written, data.size() - written);
        if (n < 0) {
            if (errno == EINTR) continue;
            const std::string err = std::strerror(errno);
            ::close(fd);
            std::filesystem::remove(path, ec);
            if (errorOut) *errorOut = err;
            return false;
        }
        written += static_cast<std::size_t>(n);
    }
    ::close(fd);
    return true;
#else
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs) {
        if (errorOut) *errorOut = "Could not create handoff file.";
        return false;
    }
    ofs.write(data.data(), static_cast<std::streamsize>(data.size()));
    ofs.flush();
    if (!ofs) {
        if (errorOut) *errorOut = "Failed writing handoff file.";
        return false;
    }
    return true;
#endif
}

std::optional<LaunchHandoffRequest> readHandoffFile(
    const std::filesystem::path& path,
    bool deleteAfterRead,
    std::string* errorOut
) {
    std::error_code ec;
    if (path.empty() || !std::filesystem::exists(path, ec)) {
        if (errorOut) *errorOut = "Handoff file does not exist.";
        return std::nullopt;
    }

    std::string raw;
    {
        std::ifstream ifs(path, std::ios::binary);
        if (!ifs) {
            if (errorOut) *errorOut = "Failed to open handoff file.";
            return std::nullopt;
        }
        std::ostringstream ss;
        ss << ifs.rdbuf();
        raw = ss.str();
    }

    if (deleteAfterRead) {
        std::filesystem::remove(path, ec);
    }

    std::istringstream in(raw);
    std::string line;
    if (!std::getline(in, line)) {
        if (errorOut) *errorOut = "Empty handoff file.";
        return std::nullopt;
    }
    if (!line.empty() && line.back() == '\r') {
        line.pop_back();
    }
    if (line != "MOVIEBLAST_HANDOFF_V1") {
        if (errorOut) *errorOut = "Unsupported MovieBlast handoff version.";
        return std::nullopt;
    }

    LaunchHandoffRequest req;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.empty()) continue;
        const auto sep = line.find('|');
        if (sep == std::string::npos) continue;
        const std::string_view key(line.data(), sep);
        const std::string val = unescapeField(std::string_view(line.data() + sep + 1, line.size() - sep - 1));

        if (key == "MEDIA") req.mediaUri = val;
        else if (key == "FALLBACK") req.fallbackStreamUrl = val;
        else if (key == "TITLE") req.displayTitle = val;
        else if (key == "FSENC") req.filenameEncoding = val;
        else if (key == "USER") req.credUsername = val;
        else if (key == "PASS") req.credPassword = val;
        else if (key == "DOMAIN") req.credDomain = val;
        else if (key == "HAS_CREDS") req.hasCredentials = (val == "1");
        else if (key == "SAVE_CREDS") req.saveCredentials = (val == "1");
        else if (key == "SUB") req.subtitleUri = val;
    }

    if (!req.valid()) {
        if (errorOut) *errorOut = "Handoff file missing media URI.";
        return std::nullopt;
    }
    return req;
}

} // namespace movieblast::core
