#pragma once

#include <kitfs/Stream.hpp>

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

namespace movieblast::core {

// Thread-safe, cancellable read-ahead buffer wrapping any kitfs::InputStream
// (Local, SMB2/SMB3, WebDAV/WebDAVS Range, FTP). Minimizes tiny demuxer reads
// over high-latency networks, prefetches the next sequential block in the
// background while LibVLC decodes, and supports instant O(1) seek + cancellation.
class BufferedVfsStream {
public:
    static constexpr std::size_t kDefaultBlockSize = 2 * 1024 * 1024; // 2 MB

    explicit BufferedVfsStream(
        std::unique_ptr<kitfs::InputStream> underlying,
        std::size_t blockSize = kDefaultBlockSize
    );
    ~BufferedVfsStream();

    BufferedVfsStream(const BufferedVfsStream&) = delete;
    BufferedVfsStream& operator=(const BufferedVfsStream&) = delete;

    // Reads up to `count` bytes into `dst`. Returns bytes read, 0 on EOF, or -1 on error/cancel.
    std::ptrdiff_t read(void* dst, std::size_t count);

    // Seeks to absolute byte `offset`. Returns true on success.
    bool seek(std::uint64_t offset);

    std::uint64_t tell() const noexcept;
    std::optional<std::uint64_t> size() const noexcept;
    bool canSeek() const noexcept;

    // Immediately aborts any future reads/seeks (safe to call from UI thread during stop/switch).
    void cancel() noexcept;
    bool isCancelled() const noexcept { return cancelled_.load(std::memory_order_acquire); }
    void close() noexcept;

private:
    bool readBlockFromStream(std::uint64_t targetOffset, std::vector<std::uint8_t>& outBuf);
    void schedulePrefetchLocked(std::uint64_t nextOffset);
    void prefetchLoop();

    mutable std::mutex mutex_;
    std::mutex streamMutex_;
    std::condition_variable prefetchCv_;
    std::unique_ptr<kitfs::InputStream> stream_;
    std::size_t blockSize_ { kDefaultBlockSize };
    std::optional<std::uint64_t> totalSize_;
    bool seekable_ { false };

    std::uint64_t logicalCursor_ { 0 };
    std::uint64_t streamCursor_ { 0 };
    std::uint64_t bufStart_ { 0 };
    std::vector<std::uint8_t> buffer_;

    // Single-slot sequential read-ahead buffer.
    bool prefetchReady_ { false };
    std::uint64_t prefetchStart_ { 0 };
    std::vector<std::uint8_t> prefetchBuffer_;
    bool prefetchRequested_ { false };
    std::uint64_t prefetchTargetOffset_ { 0 };
    bool prefetchStop_ { false };
    std::thread prefetchThread_;

    std::atomic<bool> cancelled_ { false };
};

} // namespace movieblast::core
