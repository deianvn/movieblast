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

    std::lock_guard<std::mutex> lock(mutex_);
    if (cancelled_.load(std::memory_order_acquire) || !stream_) {
        return -1;
    }
    if (totalSize_.has_value() && logicalCursor_ >= *totalSize_) {
        return 0;
    }

    auto* out = static_cast<std::uint8_t*>(dst);
    std::size_t totalRead = 0;

    while (totalRead < count) {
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
            // If caller requested a huge contiguous read larger than blockSize_ and we are aligned,
            // read straight into buffer up to blockSize_ (keeps latency bounded and responsive to cancel).
            if (!refillLocked(logicalCursor_)) {
                return totalRead > 0 ? static_cast<std::ptrdiff_t>(totalRead) : -1;
            }
            if (buffer_.empty()) {
                break; // EOF
            }
        }

        const std::size_t offsetInBuf = static_cast<std::size_t>(logicalCursor_ - bufStart_);
        const std::size_t avail = buffer_.size() - offsetInBuf;
        if (avail == 0) {
            break;
        }
        const std::size_t toCopy = std::min(count - totalRead, avail);
        std::memcpy(out + totalRead, buffer_.data() + offsetInBuf, toCopy);
        totalRead += toCopy;
        logicalCursor_ += toCopy;

        // Return promptly once we have delivered bytes (matches standard POSIX/LibVLC read semantics
        // and prevents unnecessary extra network round-trips when LibVLC asks for a big chunk).
        if (totalRead > 0) {
            break;
        }
    }

    return static_cast<std::ptrdiff_t>(totalRead);
}

bool BufferedVfsStream::refillLocked(std::uint64_t targetOffset) {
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

    buffer_.resize(blockSize_);
    std::size_t filled = 0;

    // Fill one chunk cleanly; stop at EOF or after first non-empty read if network delivered a chunk.
    auto r = stream_->read(buffer_.data(), blockSize_);
    if (!r) {
        buffer_.clear();
        return false;
    }
    filled = r.value();

    // If underlying stream returned a small slice (e.g. partial socket/SMB packet) while not EOF,
    // top up to at least 64 KB unless EOF so LibVLC demuxing stays fast.
    const std::size_t minTarget = std::min<std::size_t>(64 * 1024, blockSize_);
    while (filled > 0 && filled < minTarget && !cancelled_.load(std::memory_order_acquire)) {
        auto r2 = stream_->read(buffer_.data() + filled, blockSize_ - filled);
        if (!r2) {
            break;
        }
        if (r2.value() == 0) {
            break; // EOF
        }
        filled += r2.value();
    }

    buffer_.resize(filled);
    bufStart_ = streamCursor_;
    streamCursor_ += filled;
    return true;
}

bool BufferedVfsStream::seek(std::uint64_t offset) {
    if (cancelled_.load(std::memory_order_acquire)) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (!stream_ || !seekable_) {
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
}

void BufferedVfsStream::close() noexcept {
    cancelled_.store(true, std::memory_order_release);
    std::lock_guard<std::mutex> lock(mutex_);
    if (stream_) {
        stream_->close();
        stream_.reset();
    }
    buffer_.clear();
}

} // namespace movieblast::core
