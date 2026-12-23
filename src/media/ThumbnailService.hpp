#pragma once

#include <kitfs/Resource.hpp>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace movieblast::media {

struct ThumbnailImage {
    int segmentIndex { -1 };
    int width { 0 };
    int height { 0 };
    std::vector<std::uint8_t> rgbaPixels; // Tightly packed RGBA8888

    bool valid() const noexcept {
        return segmentIndex >= 0 && width > 0 && height > 0 &&
            rgbaPixels.size() >= static_cast<std::size_t>(width) * height * 4;
    }
};

// Non-blocking asynchronous 10-second preview thumbnail loader.
// Prioritizes whichever 10-second segment the user is currently hovering during scrubbing,
// cancels stale requests immediately, caches decoded 240x135 thumbnails in memory (LRU)
// and on disk, and NEVER blocks playback or UI input.
class ThumbnailService {
public:
    using Generator = std::function<std::optional<ThumbnailImage>(int, const std::atomic<std::uint64_t>&, std::uint64_t)>;
    static constexpr int kThumbWidth = 240;
    static constexpr int kThumbHeight = 135;

    explicit ThumbnailService(
        std::filesystem::path cacheDir = {},
        bool useSyntheticGenerator = false,
        Generator generator = {}
    );
    ~ThumbnailService();

    ThumbnailService(const ThumbnailService&) = delete;
    ThumbnailService& operator=(const ThumbnailService&) = delete;

    // Starts background preview extraction for `videoResource` (cancels any previous video).
    void openForMedia(
        kitfs::Resource videoResource,
        std::int64_t durationMs,
        std::int64_t segmentDurationMs = 10000
    );

    // Starts background preview extraction for a direct stream URL (e.g. FileBlast loopback HTTP fallback).
    void openForDirectUrl(
        std::string directUrl,
        std::string cacheKeyUri,
        std::int64_t durationMs,
        std::int64_t segmentDurationMs = 10000
    );

    void updateDuration(std::int64_t durationMs);

    // Replaces the worker priority queue so the hovered segment (and its neighbors) decode first!
    void requestPrioritySegments(const std::vector<int>& orderedSegments);

    // Diagnostic revision for submitted preview priorities (not individual input events).
    std::uint64_t priorityRequestRevision() const noexcept { return requestRevision_.load(); }

    // Non-blocking O(1) cache lookup. Returns std::nullopt if still loading.
    std::optional<ThumbnailImage> getThumbnail(int segmentIndex) const;

    // Returns how many 10-second preview thumbnails are currently cached for the active media.
    std::size_t cachedCount() const;

    void stop();

private:
    struct MediaJob {
        std::uint64_t generation;
        kitfs::Resource resource;
        std::string directUrl, cacheKey;
        std::int64_t segmentMs;
    };
    void dispatchLoop();
    void workerLoop(
        std::uint64_t generation,
        kitfs::Resource resource,
        std::string directUrl,
        std::string cacheKeyUri,
        std::int64_t segmentMs
    );
    std::optional<ThumbnailImage> tryLoadFromDisk(const std::string& mediaKey, int segmentIndex) const;
    void saveToDisk(const std::string& mediaKey, const ThumbnailImage& img) const;
    void putCache(ThumbnailImage img, std::uint64_t generation);

    static std::string hashMediaUri(std::string_view uri);
    static ThumbnailImage makeSyntheticThumbnail(int segmentIndex);

    std::filesystem::path cacheDir_;
    bool useSynthetic_ { false };
    Generator generator_;
    std::size_t maxCacheEntries_ { 180 };

    mutable std::mutex cacheMutex_;
    std::list<int> lruOrder_;
    std::unordered_map<int, std::pair<ThumbnailImage, std::list<int>::iterator>> cache_;

    mutable std::mutex workMutex_;
    std::condition_variable workCv_;
    std::vector<int> priorityQueue_;
    std::optional<MediaJob> pendingMedia_;
    std::atomic<std::int64_t> durationMs_ { 0 };
    std::atomic<std::uint64_t> generation_ { 0 };
    std::atomic<std::uint64_t> requestRevision_ { 0 };
    std::atomic<bool> stopRequested_ { false };
    std::atomic<bool> shuttingDown_ { false };
    std::thread workerThread_;
};

} // namespace movieblast::media
