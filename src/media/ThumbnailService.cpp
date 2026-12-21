#include "media/ThumbnailService.hpp"
#include "media/MediaEngine.hpp"
#include "core/BufferedVfsStream.hpp"

#if MOVIEBLAST_HAS_LIBVLC
#include <vlc/vlc.h>
#endif

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#if defined(__APPLE__) || defined(__ANDROID__) || defined(__linux__)
#include <pthread.h>
#endif
#if defined(__ANDROID__)
#include <sys/resource.h>
#include <unistd.h>
#endif

namespace movieblast::media {
namespace {

struct RawThumbHeader {
    char magic[4]; // "MBTH"
    std::uint32_t width;
    std::uint32_t height;
};

#if MOVIEBLAST_HAS_LIBVLC
struct ThumbVlcSession {
    libvlc_instance_t* vlc { nullptr };
    libvlc_media_t* media { nullptr };
    libvlc_media_player_t* player { nullptr };

    struct StreamCtx {
        kitfs::Resource resource;
        std::mutex mutex;
        std::vector<std::shared_ptr<core::BufferedVfsStream>> live;
        std::atomic<bool> cancelled { false };
    };
    struct Handle {
        std::shared_ptr<core::BufferedVfsStream> stream;
    };

    std::shared_ptr<StreamCtx> streamCtx;
    std::mutex frameMutex;
    std::condition_variable frameCv;
    std::vector<std::uint8_t> staging;
    std::vector<std::uint8_t> captured;
    std::atomic<bool> captureArmed { false };
    bool frameReady { false };

    static int openCb(void* opaque, void** datap, std::uint64_t* sizep) {
        auto* ctx = static_cast<StreamCtx*>(opaque);
        if (!ctx || ctx->cancelled.load(std::memory_order_acquire)) return -1;
        auto res = ctx->resource.openRead();
        if (!res) return -1;
        auto buf = std::make_shared<core::BufferedVfsStream>(std::move(*res), 256 * 1024);
        {
            std::lock_guard<std::mutex> lock(ctx->mutex);
            ctx->live.push_back(buf);
        }
        if (sizep) *sizep = buf->size().value_or(UINT64_MAX);
        *datap = new Handle { std::move(buf) };
        return 0;
    }

    static ssize_t readCb(void* opaque, unsigned char* buf, std::size_t len) {
        auto* h = static_cast<Handle*>(opaque);
        return (h && h->stream) ? static_cast<ssize_t>(h->stream->read(buf, len)) : -1;
    }

    static int seekCb(void* opaque, std::uint64_t offset) {
        auto* h = static_cast<Handle*>(opaque);
        return (h && h->stream && h->stream->seek(offset)) ? 0 : -1;
    }

    static void closeCb(void* opaque) {
        auto* h = static_cast<Handle*>(opaque);
        if (!h) return;
        if (h->stream) h->stream->close();
        delete h;
    }

    static void* lockCb(void* opaque, void** planes) {
        auto* self = static_cast<ThumbVlcSession*>(opaque);
        self->frameMutex.lock();
        *planes = self->staging.data();
        return nullptr;
    }

    static void unlockCb(void* opaque, void*, void* const*) {
        auto* self = static_cast<ThumbVlcSession*>(opaque);
        self->frameMutex.unlock();
    }

    static void displayCb(void* opaque, void*) {
        auto* self = static_cast<ThumbVlcSession*>(opaque);
        if (!self->captureArmed.load(std::memory_order_acquire)) return;
        {
            std::lock_guard<std::mutex> lock(self->frameMutex);
            self->captured = self->staging;
            self->frameReady = true;
            self->captureArmed.store(false, std::memory_order_release);
        }
        self->frameCv.notify_all();
    }

    bool open(const kitfs::Resource& resource, const std::string& directUrl = {}) {
#if defined(MOVIEBLAST_DEFAULT_VLC_PLUGINS_DIR)
        if (!std::getenv("VLC_PLUGIN_PATH")) {
            setenv("VLC_PLUGIN_PATH", MOVIEBLAST_DEFAULT_VLC_PLUGINS_DIR, 0);
        }
#endif
        const char* args[] = {
            "--no-audio",
            "--no-spu",
            "--no-osd",
            "--quiet",
            "--no-video-title-show",
            "--avcodec-fast",
            "--avcodec-skiploopfilter=4",
            "--network-caching=800",
#if defined(__ANDROID__)
            "--codec=avcodec,all",
            "--avcodec-hw=none",
            "--no-mediacodec-dr",
            "--avcodec-threads=1",
#endif
        };
        vlc = libvlc_new(static_cast<int>(sizeof(args) / sizeof(args[0])), args);
        if (!vlc) return false;

        if (!directUrl.empty()) {
            media = libvlc_media_new_location(vlc, directUrl.c_str());
        } else if (auto local = resource.uri().toLocalPath(); local.has_value()) {
            media = libvlc_media_new_path(vlc, local->string().c_str());
        } else {
            streamCtx = std::make_shared<StreamCtx>();
            streamCtx->resource = resource;
            media = libvlc_media_new_callbacks(
                vlc, &openCb, &readCb, &seekCb, &closeCb, streamCtx.get()
            );
        }
        if (!media) {
            close();
            return false;
        }
        const bool remote = !directUrl.empty() || !resource.uri().toLocalPath().has_value();
        const auto name = directUrl.empty() ? resource.name() : directUrl;
        if (shouldUseFfmpegDemux(core::PlaybackMode::Auto, name, remote)) {
            libvlc_media_add_option(media, ":demux=avformat");
        }
        player = libvlc_media_player_new_from_media(media);
        if (!player) {
            close();
            return false;
        }
        staging.resize(
            static_cast<std::size_t>(ThumbnailService::kThumbWidth) *
            ThumbnailService::kThumbHeight * 4u
        );
        libvlc_video_set_format(
            player,
            "RGBA",
            static_cast<unsigned>(ThumbnailService::kThumbWidth),
            static_cast<unsigned>(ThumbnailService::kThumbHeight),
            static_cast<unsigned>(ThumbnailService::kThumbWidth * 4)
        );
        libvlc_video_set_callbacks(player, &lockCb, &unlockCb, &displayCb, this);
        if (libvlc_media_player_play(player) != 0) {
            close();
            return false;
        }
        return true;
    }

    std::optional<ThumbnailImage> grabAtMs(
        int segmentIndex,
        std::int64_t timeMs,
        const std::atomic<std::uint64_t>& genAtom,
        std::uint64_t expectedGen
    ) {
        if (!player) return std::nullopt;
        const auto readyDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        libvlc_media_player_set_pause(player, 0);
        // Opening is asynchronous. Issuing the timestamp before the input is
        // ready silently captures the start of the movie instead of the target.
        while (true) {
            if (genAtom.load(std::memory_order_acquire) != expectedGen) return std::nullopt;
            const auto state = libvlc_media_player_get_state(player);
            if (state == libvlc_Error || std::chrono::steady_clock::now() >= readyDeadline) return std::nullopt;
            if ((state == libvlc_Playing || state == libvlc_Paused) &&
                (timeMs == 0 || libvlc_media_player_is_seekable(player))) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        {
            std::lock_guard<std::mutex> lock(frameMutex);
            frameReady = false;
            captured.clear();
        }
        libvlc_media_player_set_time(player, static_cast<libvlc_time_t>(timeMs));
        // Brief arm delay lets the decoder jump before grabbing a frame at the target timestamp.
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
        if (genAtom.load(std::memory_order_acquire) != expectedGen) {
            return std::nullopt;
        }
        captureArmed.store(true, std::memory_order_release);

        std::unique_lock<std::mutex> lock(frameMutex);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(2200);
        while (!frameReady && genAtom.load(std::memory_order_acquire) == expectedGen &&
               std::chrono::steady_clock::now() < deadline) {
            frameCv.wait_for(lock, std::chrono::milliseconds(20));
        }
        const bool ok = frameReady;
        captureArmed.store(false, std::memory_order_release);
        auto pixels = std::move(captured);
        lock.unlock(); // VLC calls must not hold a mutex needed by its video callbacks.
        libvlc_media_player_set_pause(player, 1);

        if (!ok || pixels.empty() ||
            genAtom.load(std::memory_order_acquire) != expectedGen) {
            return std::nullopt;
        }
        ThumbnailImage img;
        img.segmentIndex = segmentIndex;
        img.width = ThumbnailService::kThumbWidth;
        img.height = ThumbnailService::kThumbHeight;
        img.rgbaPixels = std::move(pixels);
        return img;
    }

    void close() {
        if (streamCtx) {
            streamCtx->cancelled.store(true, std::memory_order_release);
            std::lock_guard<std::mutex> lock(streamCtx->mutex);
            for (auto& s : streamCtx->live) {
                if (s) s->cancel();
            }
        }
        if (player) {
            libvlc_media_player_stop(player);
            libvlc_media_player_release(player);
            player = nullptr;
        }
        if (media) {
            libvlc_media_release(media);
            media = nullptr;
        }
        if (vlc) {
            libvlc_release(vlc);
            vlc = nullptr;
        }
        streamCtx.reset();
    }

    ~ThumbVlcSession() { close(); }
};
#endif

} // namespace

ThumbnailService::ThumbnailService(std::filesystem::path cacheDir, bool useSyntheticGenerator, Generator generator)
    : cacheDir_(std::move(cacheDir)), useSynthetic_(useSyntheticGenerator), generator_(std::move(generator)) {
    workerThread_ = std::thread([this] { dispatchLoop(); });
}

ThumbnailService::~ThumbnailService() {
    stop();
    shuttingDown_ = true;
    workCv_.notify_all();
    if (workerThread_.joinable()) workerThread_.join();
}

std::string ThumbnailService::hashMediaUri(std::string_view uri) {
    // 64-bit FNV-1a hex key for disk cache subdirectory
    std::uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : uri) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    char buf[20] {};
    std::snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(h));
    return buf;
}

ThumbnailImage ThumbnailService::makeSyntheticThumbnail(int segmentIndex) {
    ThumbnailImage img;
    img.segmentIndex = segmentIndex;
    img.width = kThumbWidth;
    img.height = kThumbHeight;
    img.rgbaPixels.resize(static_cast<std::size_t>(kThumbWidth * kThumbHeight * 4), 255);

    const std::uint8_t r0 = static_cast<std::uint8_t>(40 + (segmentIndex * 43) % 180);
    const std::uint8_t g0 = static_cast<std::uint8_t>(55 + (segmentIndex * 71) % 160);
    const std::uint8_t b0 = static_cast<std::uint8_t>(90 + (segmentIndex * 29) % 140);

    for (int y = 0; y < kThumbHeight; ++y) {
        for (int x = 0; x < kThumbWidth; ++x) {
            const std::size_t idx = static_cast<std::size_t>((y * kThumbWidth + x) * 4);
            const bool band = ((x + y + segmentIndex * 11) % 28) < 14;
            img.rgbaPixels[idx + 0] = band ? r0 : static_cast<std::uint8_t>(r0 * 0.78f);
            img.rgbaPixels[idx + 1] = band ? g0 : static_cast<std::uint8_t>(g0 * 0.78f);
            img.rgbaPixels[idx + 2] = band ? b0 : static_cast<std::uint8_t>(b0 * 0.85f);
            img.rgbaPixels[idx + 3] = 255;
        }
    }
    return img;
}

std::optional<ThumbnailImage> ThumbnailService::tryLoadFromDisk(
    const std::string& mediaKey,
    int segmentIndex
) const {
    if (cacheDir_.empty()) return std::nullopt;
    const auto path = cacheDir_ / mediaKey / ("seg_" + std::to_string(segmentIndex) + ".mbth");
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) return std::nullopt;

    RawThumbHeader hdr {};
    ifs.read(reinterpret_cast<char*>(&hdr), sizeof(hdr));
    if (!ifs || std::memcmp(hdr.magic, "MBTH", 4) != 0 ||
        hdr.width == 0 || hdr.width > 640 || hdr.height == 0 || hdr.height > 360) {
        return std::nullopt;
    }

    ThumbnailImage img;
    img.segmentIndex = segmentIndex;
    img.width = static_cast<int>(hdr.width);
    img.height = static_cast<int>(hdr.height);
    img.rgbaPixels.resize(static_cast<std::size_t>(hdr.width) * hdr.height * 4u);
    ifs.read(
        reinterpret_cast<char*>(img.rgbaPixels.data()),
        static_cast<std::streamsize>(img.rgbaPixels.size())
    );
    if (!ifs) return std::nullopt;
    return img;
}

void ThumbnailService::saveToDisk(const std::string& mediaKey, const ThumbnailImage& img) const {
    if (cacheDir_.empty() || !img.valid()) return;
    std::error_code ec;
    const auto dir = cacheDir_ / mediaKey;
    std::filesystem::create_directories(dir, ec);
    if (ec) return;

    const auto path = dir / ("seg_" + std::to_string(img.segmentIndex) + ".mbth");
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs) return;
    RawThumbHeader hdr { { 'M', 'B', 'T', 'H' }, static_cast<std::uint32_t>(img.width), static_cast<std::uint32_t>(img.height) };
    ofs.write(reinterpret_cast<const char*>(&hdr), sizeof(hdr));
    ofs.write(
        reinterpret_cast<const char*>(img.rgbaPixels.data()),
        static_cast<std::streamsize>(img.rgbaPixels.size())
    );
}

void ThumbnailService::putCache(ThumbnailImage img, std::uint64_t generation) {
    if (!img.valid()) return;
    std::lock_guard<std::mutex> lock(cacheMutex_);
    if (generation_.load() != generation) return;
    const int seg = img.segmentIndex;
    if (const auto it = cache_.find(seg); it != cache_.end()) {
        lruOrder_.erase(it->second.second);
        lruOrder_.push_front(seg);
        it->second.first = std::move(img);
        it->second.second = lruOrder_.begin();
        return;
    }
    if (cache_.size() >= maxCacheEntries_ && !lruOrder_.empty()) {
        const int victim = lruOrder_.back();
        lruOrder_.pop_back();
        cache_.erase(victim);
    }
    lruOrder_.push_front(seg);
    cache_.emplace(seg, std::make_pair(std::move(img), lruOrder_.begin()));
}

void ThumbnailService::openForMedia(
    kitfs::Resource videoResource,
    std::int64_t durationMs,
    std::int64_t segmentDurationMs
) {
    stop();

    {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        cache_.clear();
        lruOrder_.clear();
    }

    durationMs_.store(std::max<std::int64_t>(0, durationMs), std::memory_order_release);
    stopRequested_.store(false, std::memory_order_release);
    const std::uint64_t gen = ++generation_;

    const std::string keyUri = videoResource.uriString();
    {
        std::lock_guard<std::mutex> lock(workMutex_);
        priorityQueue_ = { 0 };
        pendingMedia_ = MediaJob { gen, std::move(videoResource), {}, keyUri,
                                  std::max<std::int64_t>(1000, segmentDurationMs) };
    }
    workCv_.notify_all();
}

void ThumbnailService::openForDirectUrl(
    std::string directUrl,
    std::string cacheKeyUri,
    std::int64_t durationMs,
    std::int64_t segmentDurationMs
) {
    stop();

    {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        cache_.clear();
        lruOrder_.clear();
    }

    durationMs_.store(std::max<std::int64_t>(0, durationMs), std::memory_order_release);
    stopRequested_.store(false, std::memory_order_release);
    const std::uint64_t gen = ++generation_;

    if (cacheKeyUri.empty()) {
        cacheKeyUri = directUrl;
    }
    {
        std::lock_guard<std::mutex> lock(workMutex_);
        priorityQueue_ = { 0 };
        pendingMedia_ = MediaJob { gen, {}, std::move(directUrl), std::move(cacheKeyUri),
                                  std::max<std::int64_t>(1000, segmentDurationMs) };
    }
    workCv_.notify_all();
}

void ThumbnailService::updateDuration(std::int64_t durationMs) {
    if (durationMs > 0) {
        durationMs_.store(durationMs, std::memory_order_release);
        workCv_.notify_all();
    }
}

void ThumbnailService::requestPrioritySegments(const std::vector<int>& orderedSegments) {
    {
        std::lock_guard<std::mutex> lock(workMutex_);
        const auto count = std::min<std::size_t>(3, orderedSegments.size());
        priorityQueue_.assign(orderedSegments.begin(), orderedSegments.begin() + count);
        ++requestRevision_;
    }
    workCv_.notify_all();
}

std::optional<ThumbnailImage> ThumbnailService::getThumbnail(int segmentIndex) const {
    std::unique_lock lock(cacheMutex_, std::try_to_lock);
    if (!lock) return std::nullopt;
    const auto it = cache_.find(segmentIndex);
    if (it == cache_.end()) {
        return std::nullopt;
    }
    return it->second.first;
}

std::size_t ThumbnailService::cachedCount() const {
    std::lock_guard<std::mutex> lock(cacheMutex_);
    return cache_.size();
}

void ThumbnailService::stop() {
    ++generation_;
    ++requestRevision_;
    stopRequested_.store(true, std::memory_order_release);
    workCv_.notify_all();
    {
        std::lock_guard<std::mutex> lock(workMutex_);
        priorityQueue_.clear();
        pendingMedia_.reset();
    }
}

void ThumbnailService::dispatchLoop() {
#if defined(__APPLE__)
    pthread_setname_np("MB-Preview");
#elif defined(__ANDROID__) || defined(__linux__)
    pthread_setname_np(pthread_self(), "MB-Preview");
#endif
#if defined(__ANDROID__)
    // Preview decoding must yield CPU time to remote input, drawing, and audio/video.
    setpriority(PRIO_PROCESS, static_cast<id_t>(gettid()), 10);
#endif
    while (!shuttingDown_.load()) {
        std::optional<MediaJob> job;
        {
            std::unique_lock lock(workMutex_);
            workCv_.wait(lock, [this] { return shuttingDown_.load() || pendingMedia_.has_value(); });
            if (shuttingDown_.load()) break;
            job = std::move(pendingMedia_);
            pendingMedia_.reset();
        }
        workerLoop(job->generation, std::move(job->resource), std::move(job->directUrl),
                   std::move(job->cacheKey), job->segmentMs);
    }
}

void ThumbnailService::workerLoop(
    std::uint64_t generation,
    kitfs::Resource resource,
    std::string directUrl,
    std::string cacheKeyUri,
    std::int64_t segmentMs
) {
    const std::string mediaKey = hashMediaUri((cacheKeyUri.empty() ? resource.uriString() : cacheKeyUri) + "|preview-v2");

#if MOVIEBLAST_HAS_LIBVLC
    std::unique_ptr<ThumbVlcSession> vlcSess;
    bool vlcAttempted = false;
#endif

    while (!stopRequested_.load(std::memory_order_acquire) &&
           generation_.load(std::memory_order_acquire) == generation) {
        int nextSeg = -1;
        std::uint64_t revision = 0;
        {
            std::unique_lock<std::mutex> lock(workMutex_);
            if (generation_.load() != generation) return;
            // Pick highest-priority uncached requested segment first
            auto pickFromQueue = [&]() -> int {
                for (auto it = priorityQueue_.begin(); it != priorityQueue_.end();) {
                    const int s = *it;
                    it = priorityQueue_.erase(it);
                    if (s >= 0 && !getThumbnail(s).has_value()) {
                        return s;
                    }
                }
                return -1;
            };

            nextSeg = pickFromQueue();

            if (nextSeg < 0) {
                workCv_.wait_for(lock, std::chrono::milliseconds(200), [&]() {
                    return stopRequested_.load(std::memory_order_acquire) ||
                        generation_.load(std::memory_order_acquire) != generation ||
                        !priorityQueue_.empty();
                });
                continue;
            }
            revision = requestRevision_.load();
        }

        if (stopRequested_.load(std::memory_order_acquire) ||
            generation_.load(std::memory_order_acquire) != generation) {
            break;
        }

        // 1. Check disk cache first (instant!)
        if (auto diskImg = tryLoadFromDisk(mediaKey, nextSeg); diskImg.has_value()) {
            if (requestRevision_.load() == revision) putCache(std::move(*diskImg), generation);
            continue;
        }

        // 2. Decode preview frame for segment `nextSeg` (10-second timestamp)
        if (useSynthetic_ || generator_) {
            auto img = generator_ ? generator_(nextSeg, requestRevision_, revision)
                                  : std::optional<ThumbnailImage>(makeSyntheticThumbnail(nextSeg));
            if (img && requestRevision_.load() == revision) {
                saveToDisk(mediaKey, *img);
                if (requestRevision_.load() == revision) putCache(std::move(*img), generation);
            }
            continue;
        }

#if MOVIEBLAST_HAS_LIBVLC
        if (!vlcAttempted) {
            vlcAttempted = true;
            auto sess = std::make_unique<ThumbVlcSession>();
            if (sess->open(resource, directUrl)) {
                vlcSess = std::move(sess);
            }
        }
        if (vlcSess && requestRevision_.load() == revision) {
            const std::int64_t tsMs = static_cast<std::int64_t>(nextSeg) * segmentMs;
            if (auto img = vlcSess->grabAtMs(nextSeg, tsMs, requestRevision_, revision);
                img.has_value()) {
                if (requestRevision_.load() == revision) {
                    saveToDisk(mediaKey, *img);
                    if (requestRevision_.load() == revision) putCache(std::move(*img), generation);
                }
            }
        } else {
            // Back off cleanly if thumbnail decoder couldn't open (e.g. offline/unsupported)
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
        }
#else
        (void)directUrl;
        ThumbnailImage img = makeSyntheticThumbnail(nextSeg);
        putCache(std::move(img), generation);
#endif
    }
}

} // namespace movieblast::media
