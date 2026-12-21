#include "TestHarness.hpp"

#include "core/BufferedVfsStream.hpp"
#include "core/PlayerConfig.hpp"
#include "media/ThumbnailService.hpp"
#include "media/MediaEngine.hpp"
#if MOVIEBLAST_HAS_LIBVLC
#include "media/VlcMediaEngine.hpp"
#endif

#include <kitfs/kitfs.hpp>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <thread>
#include <vector>

namespace {

using namespace movieblast::core;
using namespace movieblast::media;

class CountingSeekableStream final : public kitfs::InputStream {
public:
    explicit CountingSeekableStream(std::size_t sizeBytes) : data_(sizeBytes) {
        for (std::size_t i = 0; i < sizeBytes; ++i) {
            data_[i] = static_cast<std::uint8_t>((i * 31u + 7u) & 0xFFu);
        }
    }

    kitfs::Result<std::size_t> read(void* buf, std::size_t count) override {
        ++readCalls;
        if (pos_ >= data_.size()) return static_cast<std::size_t>(0);
        const std::size_t n = std::min(count, data_.size() - pos_);
        std::memcpy(buf, data_.data() + pos_, n);
        pos_ += n;
        return n;
    }

    bool canSeek() const noexcept override { return true; }
    kitfs::Result<std::uint64_t> seek(std::uint64_t offset) override {
        ++seekCalls;
        pos_ = std::min<std::size_t>(static_cast<std::size_t>(offset), data_.size());
        return static_cast<std::uint64_t>(pos_);
    }
    std::uint64_t tell() const noexcept override { return pos_; }
    std::optional<std::uint64_t> size() const noexcept override { return data_.size(); }
    void close() noexcept override {}

    std::atomic<int> readCalls { 0 };
    std::atomic<int> seekCalls { 0 };

private:
    std::vector<std::uint8_t> data_;
    std::size_t pos_ { 0 };
};

void testBufferedVfsStreamReadAheadSeekAndCancel() {
    auto underlying = std::make_unique<CountingSeekableStream>(1024 * 1024); // 1 MB
    auto* rawPtr = underlying.get();

    BufferedVfsStream buf(std::move(underlying), 256 * 1024);
    MB_REQUIRE(buf.canSeek() && buf.size().value() == 1024 * 1024, "Size and seekable preserved");

    // 32 small 4 KB reads (128 KB total) should hit RAM buffer after just ONE underlying read!
    std::uint8_t chunk[4096] {};
    for (int i = 0; i < 32; ++i) {
        const auto got = buf.read(chunk, sizeof(chunk));
        MB_REQUIRE(got == 4096, "Read 4 KB cleanly");
        const std::size_t base = static_cast<std::size_t>(i) * 4096u;
        MB_REQUIRE(chunk[0] == static_cast<std::uint8_t>((base * 31u + 7u) & 0xFFu), "Byte content accurate");
    }
    MB_REQUIRE(rawPtr->readCalls.load() == 1, "32 small reads coalesced into 1 network block read");

    // Seek backward inside cached 256 KB window -> ZERO underlying seek/read calls!
    MB_REQUIRE(buf.seek(1024), "Seek inside cached window");
    MB_REQUIRE(buf.read(chunk, 64) == 64, "Read after in-window seek");
    MB_REQUIRE(chunk[0] == static_cast<std::uint8_t>((1024u * 31u + 7u) & 0xFFu), "In-window seek byte matches");
    MB_REQUIRE(rawPtr->seekCalls.load() == 0 && rawPtr->readCalls.load() == 1, "In-window seek used 0 network I/O");

    // Seek past cached window -> fetches new block cleanly
    MB_REQUIRE(buf.seek(700000), "Seek to 700 KB");
    MB_REQUIRE(buf.read(chunk, 16) == 16, "Read at 700 KB");
    MB_REQUIRE(chunk[0] == static_cast<std::uint8_t>((700000u * 31u + 7u) & 0xFFu), "Out-of-window seek byte matches");

    // Cancel aborts subsequent reads immediately
    buf.cancel();
    MB_REQUIRE(buf.read(chunk, 16) == -1, "Cancelled stream aborts immediately");
}

void testPlayerConfigPersistenceAndThumbService() {
    const auto root = std::filesystem::temp_directory_path() / "movieblast_vfs_cfg_test";
    std::filesystem::remove_all(root);

    PlayerConfig cfg(root);
    MB_REQUIRE(cfg.remoteSeekMode() == RemoteSeekMode::Cec, "New configurations default to CEC");
    cfg.setRemoteSeekMode(RemoteSeekMode::Normal);
    MB_REQUIRE(cfg.load() && cfg.remoteSeekMode() == RemoteSeekMode::Cec,
               "Loading without a configuration restores the CEC default");
    MB_REQUIRE(
        cfg.upsertMount({
            "smb1", "Living Room SMB", "smb://u:p@192.168.1.50/Movies", false, std::nullopt, false,
            kitfs::TextEncoding::Cp1251
        }),
        "Upsert SMB mount"
    );
    MB_REQUIRE(
        cfg.upsertMount({
            "dav1", "Cloud WebDAVS", "webdavs://cloud.example.com/movies", false, std::nullopt, false, std::nullopt
        }),
        "Upsert WebDAVS mount"
    );
    cfg.setDefaultSubtitleEncoding("cp1253");
    cfg.setDefaultFilenameEncoding("cp1251");
    cfg.setRemoteSeekMode(RemoteSeekMode::Cec);
    cfg.setResumePositionMs("smb://192.168.1.50/Movies/Dune.mkv", 1840000);

    MovieMediaPrefs dunePrefs;
    dunePrefs.audioTrackId = 2;
    dunePrefs.showSubtitles = false;
    dunePrefs.subtitleKind = SavedSubtitleKind::External;
    dunePrefs.externalSubtitleUri = "smb://192.168.1.50/Movies/Dune.el.srt";
    dunePrefs.subtitleEncoding = "cp1253";
    dunePrefs.playbackMode = PlaybackMode::Ffmpeg;
    cfg.setMoviePrefs("smb://192.168.1.50/Movies/Dune.mkv", dunePrefs);

    MovieMediaPrefs alienPrefs;
    alienPrefs.audioTrackId = 1;
    alienPrefs.showSubtitles = true;
    alienPrefs.subtitleKind = SavedSubtitleKind::Embedded;
    alienPrefs.embeddedSubtitleTrackId = 3;
    cfg.setMoviePrefs("smb://192.168.1.50/Movies/Alien.mkv", alienPrefs);

    MB_REQUIRE(cfg.save(), "Save PlayerConfig");

    PlayerConfig reloaded(root);
    MB_REQUIRE(reloaded.load(), "Reload PlayerConfig");
    MB_REQUIRE(reloaded.customMounts().size() == 2, "2 mounts persisted");
    MB_REQUIRE(
        reloaded.customMounts()[0].rootUri == "smb://192.168.1.50/Movies",
        "Credentials stripped from persisted SMB URI"
    );
    MB_REQUIRE(
        reloaded.customMounts()[0].filenameEncoding == kitfs::TextEncoding::Cp1251,
        "Per-mount CP1251 filename encoding persisted"
    );
    MB_REQUIRE(
        !reloaded.customMounts()[1].filenameEncoding.has_value(),
        "Mount without override keeps app default encoding"
    );
    MB_REQUIRE(reloaded.defaultSubtitleEncoding() == "cp1253", "CP1253 default encoding persisted");
    MB_REQUIRE(reloaded.defaultFilenameEncoding() == "cp1251", "CP1251 default filename encoding persisted");
    MB_REQUIRE(reloaded.remoteSeekMode() == RemoteSeekMode::Cec, "Remote seeking mode persisted");
    MB_REQUIRE(
        reloaded.resumePositionMs("smb://192.168.1.50/Movies/Dune.mkv").value() == 1840000,
        "Resume position persisted"
    );
    const auto gotDune = reloaded.moviePrefs("smb://192.168.1.50/Movies/Dune.mkv");
    MB_REQUIRE(gotDune.has_value(), "Dune per-movie prefs persisted");
    MB_REQUIRE(gotDune->audioTrackId == 2, "Dune audio track persisted");
    MB_REQUIRE(gotDune->showSubtitles == false, "Dune showSubtitles=false persisted");
    MB_REQUIRE(gotDune->subtitleKind == SavedSubtitleKind::External, "Dune external sub kind persisted");
    MB_REQUIRE(gotDune->externalSubtitleUri == "smb://192.168.1.50/Movies/Dune.el.srt", "Dune ext sub URI persisted");
    MB_REQUIRE(gotDune->subtitleEncoding == std::optional<std::string>("cp1253"), "Dune sub encoding persisted");
    MB_REQUIRE(gotDune->playbackMode == PlaybackMode::Ffmpeg, "Per-movie playback mode persisted");

    const auto gotAlien = reloaded.moviePrefs("smb://192.168.1.50/Movies/Alien.mkv");
    MB_REQUIRE(gotAlien.has_value(), "Alien per-movie prefs persisted independently");
    MB_REQUIRE(gotAlien->audioTrackId == 1, "Alien audio track independent of Dune");
    MB_REQUIRE(!gotAlien->playbackMode.has_value(), "Other movie retains automatic playback selection");
    MB_REQUIRE(gotAlien->showSubtitles == true, "Alien showSubtitles=true independent of Dune");
    MB_REQUIRE(gotAlien->subtitleKind == SavedSubtitleKind::Embedded && gotAlien->embeddedSubtitleTrackId == 3,
               "Alien embedded subtitle track persisted");

    // Async ThumbnailService priority extraction + disk cache verification
    kitfs::FileSystem fs;
    const auto dummyFile = root / "demo.mkv";
    std::filesystem::create_directories(root);
    {
        auto res = fs.localResource(dummyFile);
        MB_REQUIRE(res.writeText("FAKE_VIDEO").ok(), "Write dummy video");

        ThumbnailService thumbs(reloaded.thumbCacheDir(), /*useSyntheticGenerator=*/true);
        thumbs.openForMedia(res, 600000, 10000);
        thumbs.requestPrioritySegments({ 25, 26, 24 });

        bool got25 = false;
        for (int i = 0; i < 40; ++i) {
            if (auto img = thumbs.getThumbnail(25); img.has_value() && img->valid()) {
                got25 = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
        MB_REQUIRE(got25, "Priority segment 25 decoded asynchronously");
        thumbs.stop();

        // Reload ThumbnailService pointing to same cache dir (without synthetic fallback):
        // segment 25 MUST load cleanly from the persisted .mbth disk cache.
        ThumbnailService cachedThumbs(reloaded.thumbCacheDir(), /*useSyntheticGenerator=*/false);
        cachedThumbs.openForMedia(res, 600000, 10000);
        cachedThumbs.requestPrioritySegments({ 25 });
        bool gotFromDisk = false;
        for (int i = 0; i < 40; ++i) {
            if (auto img = cachedThumbs.getThumbnail(25); img.has_value() && img->valid()) {
                gotFromDisk = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        MB_REQUIRE(gotFromDisk, "Thumbnail loaded cleanly from .mbth disk cache");
        cachedThumbs.stop();
    }

    std::filesystem::remove_all(root);
}

#if MOVIEBLAST_HAS_LIBVLC
void testLibVlcEngineInitialization() {
    VlcMediaEngine vlc;
    MB_REQUIRE(vlc.isInitialized(), "LibVLC initializes cleanly with bundled plugins path");
    MB_REQUIRE(vlc.lastError().empty(), "No LibVLC initialization errors");
    MB_REQUIRE(vlc.state() == PlaybackState::Idle, "Fresh LibVLC engine starts Idle");
}

void testAutomaticReaderFallbackStopsAfterOneRetry() {
    const auto root = std::filesystem::temp_directory_path() / "movieblast_reader_fallback_test";
    std::filesystem::create_directories(root);
    kitfs::FileSystem fs;
    auto invalidVideo = fs.localResource(root / "broken.mkv");
    MB_REQUIRE(invalidVideo.writeText("This deliberately is not a video container.").ok(), "Write invalid media");
    VlcMediaEngine engine;
    MB_REQUIRE(engine.openResource(invalidVideo), "VLC accepts asynchronous open");
    bool retried = false;
    bool finished = false;
    for (int i = 0; i < 250; ++i) {
        engine.update();
        const auto notice = engine.takePlaybackNotice();
        if (notice.find("RETRYING WITH FFmpeg") != std::string::npos) retried = true;
        if (retried && engine.state() == PlaybackState::Error) { finished = true; break; }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    MB_REQUIRE(retried && finished, "Auto retries VLC failure with FFmpeg then reports failure");
    MB_REQUIRE(engine.playbackModeDescription() == "VLC + FFmpeg", "Fallback used FFmpeg");
    for (int i = 0; i < 8; ++i) {
        engine.update();
        MB_REQUIRE(engine.takePlaybackNotice().find("RETRYING") == std::string::npos,
                   "Both failing readers do not start an endless retry loop");
    }
    engine.setPlaybackMode(PlaybackMode::Vlc);
    MB_REQUIRE(engine.openResource(invalidVideo), "Open explicit VLC mode");
    for (int i = 0; i < 100 && engine.state() != PlaybackState::Error; ++i) {
        engine.update();
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    engine.update();
    MB_REQUIRE(engine.playbackModeDescription() == "VLC", "Explicit mode disables automatic fallback");
    engine.close();
    std::filesystem::remove_all(root);
}
#endif

void testTransportStreamPlaybackSelection() {
    MB_REQUIRE(shouldUseFfmpegDemux(PlaybackMode::Auto, "smb://nas/Movies/Sonic.TS", true),
               "Remote TS uses a reader that supports callback-based duration and seeking");
    MB_REQUIRE(shouldUseFfmpegDemux(PlaybackMode::Auto, "https://server/Movie.m2ts?token=example", true),
               "Transport-stream extension detection handles URL queries");
    MB_REQUIRE(!shouldUseFfmpegDemux(PlaybackMode::Auto, "/Movies/Movie.ts", false),
               "Local VLC input keeps its working native TS reader");
    MB_REQUIRE(!shouldUseFfmpegDemux(PlaybackMode::Auto, "smb://nas/Movies/Movie.mkv", true),
               "Other containers keep their existing reader");
    MB_REQUIRE(!shouldUseFfmpegDemux(PlaybackMode::Vlc, "Movie.ts", true),
               "An explicit VLC choice overrides automatic selection");
    MB_REQUIRE(shouldUseFfmpegDemux(PlaybackMode::Ffmpeg, "Movie.mkv", false),
               "FFmpeg can also be chosen for another container");
}

void runAll() {
    testTransportStreamPlaybackSelection();
    testBufferedVfsStreamReadAheadSeekAndCancel();
    testPlayerConfigPersistenceAndThumbService();
#if MOVIEBLAST_HAS_LIBVLC
    testLibVlcEngineInitialization();
    testAutomaticReaderFallbackStopsAfterOneRetry();
#endif
}

} // namespace

int main() {
    return movieblast::test::runTestSuite("VfsAndConfigTests", &runAll);
}
