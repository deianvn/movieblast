#include "core/BufferedVfsStream.hpp"

#include <algorithm>
#include <cstring>

namespace movieblast::core {

BufferedVfsStream::BufferedVfsStream(
    std::unique_ptr<kitfs::InputStream> underlying,
    std::size_t blockSize
)
    : stream_(std::move(underlying)),
      blockSize_(std::max<std::size_t>(16 * 1024, blockSize)) {
    if (stream_) {
        totalSize_ = stream_->size();
        seekable_ = stream_->canSeek();
        logicalCursor_ = stream_->tell();
        streamCursor_ = logicalCursor_;
        if (seekable_) {
            prefetchThread_ = std::thread(&BufferedVfsStream::prefetchLoop, this);
        }
    }
}

BufferedVfsStream::~BufferedVfsStream() {
    close();
}

std::ptrdiff_t BufferedVfsStream::read(void* dst, std::size_t count) {
    if (cancelled_.load(std::memory_order_acquire) || !dst) {
        return -1;
    }
    if (count == 0) {
        return 0;
    }

    auto* out = static_cast<std::uint8_t*>(dst);
    std::size_t totalRead = 0;

    while (totalRead < count) {
        if (cancelled_.load(std::memory_order_acquire)) {
            return -1;
        }

        std::uint64_t missOffset = 0;
        bool needSyncRead = false;

        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (cancelled_.load(std::memory_order_acquire)) {
                return -1;
            }
            if (totalSize_.has_value() && logicalCursor_ >= *totalSize_) {
                break;
            }

            const bool inBuffer = !buffer_.empty() &&
                logicalCursor_ >= bufStart_ &&
                logicalCursor_ < bufStart_ + buffer_.size();

            if (!inBuffer) {
                const bool inPrefetch = prefetchReady_ && !prefetchBuffer_.empty() &&
                    logicalCursor_ >= prefetchStart_ &&
                    logicalCursor_ < prefetchStart_ + prefetchBuffer_.size();
                if (inPrefetch) {
                    buffer_.swap(prefetchBuffer_);
                    bufStart_ = prefetchStart_;
                    prefetchReady_ = false;
                    prefetchBuffer_.clear();
                    schedulePrefetchLocked(bufStart_ + buffer_.size());
                } else {
                    missOffset = logicalCursor_;
                    needSyncRead = true;
                }
            }

            if (!needSyncRead) {
                const std::size_t offsetInBuf = static_cast<std::size_t>(logicalCursor_ - bufStart_);
                const std::size_t avail = buffer_.size() - offsetInBuf;
                if (avail == 0) {
                    break;
                }
                const std::size_t toCopy = std::min(count - totalRead, avail);
                std::memcpy(out + totalRead, buffer_.data() + offsetInBuf, toCopy);
                totalRead += toCopy;
                logicalCursor_ += toCopy;
                if (totalRead > 0) {
                    break;
                }
            }
        }

        if (needSyncRead) {
            std::vector<std::uint8_t> fetched;
            if (!readBlockFromStream(missOffset, fetched)) {
                return totalRead > 0 ? static_cast<std::ptrdiff_t>(totalRead) : -1;
            }
            std::lock_guard<std::mutex> lock(mutex_);
            if (cancelled_.load(std::memory_order_acquire)) {
                return -1;
            }
            if (fetched.empty()) {
                buffer_.clear();
                bufStart_ = missOffset;
                break; // EOF
            }
            buffer_ = std::move(fetched);
            bufStart_ = missOffset;
            schedulePrefetchLocked(bufStart_ + buffer_.size());

            // Loop back to copy from buffer_ (if logicalCursor_ didn't move via concurrent seek).
        }
    }

    return static_cast<std::ptrdiff_t>(totalRead);
}

bool BufferedVfsStream::readBlockFromStream(std::uint64_t targetOffset, std::vector<std::uint8_t>& outBuf) {
    std::lock_guard<std::mutex> streamLock(streamMutex_);
    if (!stream_ || cancelled_.load(std::memory_order_acquire)) {
        return false;
    }

    if (streamCursor_ != targetOffset) {
        if (!seekable_) {
            return false;
        }
        auto seekRes = stream_->seek(targetOffset);
        if (!seekRes) {
            return false;
        }
        streamCursor_ = seekRes.value();
    }

    outBuf.resize(blockSize_);
    std::size_t filled = 0;

    auto r = stream_->read(outBuf.data(), blockSize_);
    if (!r) {
        outBuf.clear();
        return false;
    }
    filled = r.value();

    // If underlying stream returned a small slice (e.g. partial socket/SMB packet) while not EOF,
    // top up to at least 64 KB unless EOF so LibVLC demuxing stays fast.
    const std::size_t minTarget = std::min<std::size_t>(64 * 1024, blockSize_);
    while (filled > 0 && filled < minTarget && !cancelled_.load(std::memory_order_acquire)) {
        auto r2 = stream_->read(outBuf.data() + filled, blockSize_ - filled);
        if (!r2) {
            break;
        }
        if (r2.value() == 0) {
            break; // EOF
        }
        filled += r2.value();
    }

    outBuf.resize(filled);
    streamCursor_ += filled;
    return true;
}

void BufferedVfsStream::schedulePrefetchLocked(std::uint64_t nextOffset) {
    if (!seekable_ || prefetchStop_ || cancelled_.load(std::memory_order_acquire)) {
        return;
    }
    if (totalSize_.has_value() && nextOffset >= *totalSize_) {
        return;
    }
    if (prefetchReady_ && prefetchStart_ == nextOffset && !prefetchBuffer_.empty()) {
        return;
    }
    prefetchTargetOffset_ = nextOffset;
    prefetchRequested_ = true;
    prefetchCv_.notify_one();
}

void BufferedVfsStream::prefetchLoop() {
    while (true) {
        std::uint64_t target = 0;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            prefetchCv_.wait(lock, [this]() {
                return prefetchStop_ || cancelled_.load(std::memory_order_acquire) || prefetchRequested_;
            });
            if (prefetchStop_ || cancelled_.load(std::memory_order_acquire)) {
                return;
            }
            target = prefetchTargetOffset_;
            prefetchRequested_ = false;
        }

        std::vector<std::uint8_t> fetched;
        if (!readBlockFromStream(target, fetched) || fetched.empty()) {
            continue;
        }

        std::lock_guard<std::mutex> lock(mutex_);
        if (prefetchStop_ || cancelled_.load(std::memory_order_acquire)) {
            return;
        }
        // Only store if no newer seek/prefetch superseded this target.
        if (!prefetchRequested_) {
            prefetchStart_ = target;
            prefetchBuffer_ = std::move(fetched);
            prefetchReady_ = true;
        }
    }
}

bool BufferedVfsStream::seek(std::uint64_t offset) {
    if (cancelled_.load(std::memory_order_acquire)) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (!seekable_) {
        return false;
    }
    if (totalSize_.has_value()) {
        offset = std::min(offset, *totalSize_);
    }
    logicalCursor_ = offset;
    return true;
}

std::uint64_t BufferedVfsStream::tell() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return logicalCursor_;
}

std::optional<std::uint64_t> BufferedVfsStream::size() const noexcept {
    return totalSize_;
}

bool BufferedVfsStream::canSeek() const noexcept {
    return seekable_;
}

void BufferedVfsStream::cancel() noexcept {
    cancelled_.store(true, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        prefetchStop_ = true;
    }
    prefetchCv_.notify_all();
}

void BufferedVfsStream::close() noexcept {
    cancel();
    if (prefetchThread_.joinable()) {
        prefetchThread_.join();
    }
    {
        std::lock_guard<std::mutex> streamLock(streamMutex_);
        if (stream_) {
            stream_->close();
            stream_.reset();
        }
    }
    std::lock_guard<std::mutex> lock(mutex_);
    buffer_.clear();
    prefetchBuffer_.clear();
    prefetchReady_ = false;
}

} // namespace movieblast::core
