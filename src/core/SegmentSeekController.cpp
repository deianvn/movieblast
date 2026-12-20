#include "core/SegmentSeekController.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace movieblast::core {

SegmentSeekController::SegmentSeekController(std::int64_t segmentDurationMs)
    : segmentMs_(std::max<std::int64_t>(1000, segmentDurationMs)) {
}

void SegmentSeekController::reset(std::int64_t durationMs, std::int64_t initialPlaybackMs) {
    durationMs_ = std::max<std::int64_t>(0, durationMs);
    playbackMs_ = std::clamp<std::int64_t>(initialPlaybackMs, 0, durationMs_ > 0 ? durationMs_ : initialPlaybackMs);
    scrubbing_ = false;
    targetSegment_ = currentPlaybackSegment();
}

void SegmentSeekController::setPlaybackProgress(std::int64_t playbackMs, std::int64_t durationMs) {
    if (durationMs > 0) {
        durationMs_ = durationMs;
    }
    playbackMs_ = std::max<std::int64_t>(0, playbackMs);
    if (durationMs_ > 0 && playbackMs_ > durationMs_) {
        playbackMs_ = durationMs_;
    }
    if (!scrubbing_) {
        targetSegment_ = currentPlaybackSegment();
    } else {
        targetSegment_ = clampSegment(targetSegment_);
    }
}

int SegmentSeekController::totalSegments() const noexcept {
    if (durationMs_ <= 0) {
        return 1;
    }
    return static_cast<int>((durationMs_ - 1) / segmentMs_) + 1;
}

int SegmentSeekController::clampSegment(int idx) const noexcept {
    const int maxSeg = std::max(0, totalSegments() - 1);
    return std::clamp(idx, 0, maxSeg);
}

int SegmentSeekController::currentPlaybackSegment() const noexcept {
    if (playbackMs_ <= 0) {
        return 0;
    }
    return clampSegment(static_cast<int>(playbackMs_ / segmentMs_));
}

std::int64_t SegmentSeekController::targetTimeMs() const noexcept {
    const std::int64_t t = static_cast<std::int64_t>(targetSegment_) * segmentMs_;
    if (durationMs_ > 0) {
        return std::min(t, durationMs_);
    }
    return t;
}

void SegmentSeekController::stepSegment(int deltaSegments) {
    if (deltaSegments == 0) {
        return;
    }

    if (!scrubbing_) {
        scrubbing_ = true;
        const int curSeg = currentPlaybackSegment();
        if (deltaSegments > 0) {
            targetSegment_ = clampSegment(curSeg + deltaSegments);
        } else {
            // If stepping back by 1 while well inside the current 10s segment (>= 2.5s past boundary),
            // snap to the start of this segment first; otherwise jump back `deltaSegments`.
            const std::int64_t intoSeg = playbackMs_ % segmentMs_;
            if (deltaSegments == -1 && intoSeg >= 2500 && playbackMs_ > 0) {
                targetSegment_ = clampSegment(curSeg);
            } else {
                targetSegment_ = clampSegment(curSeg + deltaSegments);
            }
        }
        return;
    }

    targetSegment_ = clampSegment(targetSegment_ + deltaSegments);
}

void SegmentSeekController::selectSegment(int segmentIndex) {
    scrubbing_ = true;
    targetSegment_ = clampSegment(segmentIndex);
}

std::optional<std::int64_t> SegmentSeekController::commitSeek() {
    if (!scrubbing_) {
        return std::nullopt;
    }
    const std::int64_t committedMs = targetTimeMs();
    scrubbing_ = false;
    playbackMs_ = committedMs;
    return committedMs;
}

void SegmentSeekController::cancelScrub() {
    scrubbing_ = false;
    targetSegment_ = currentPlaybackSegment();
}

float SegmentSeekController::playbackFraction() const noexcept {
    if (durationMs_ <= 0) {
        return 0.0f;
    }
    return std::clamp(
        static_cast<float>(playbackMs_) / static_cast<float>(durationMs_),
        0.0f,
        1.0f
    );
}

float SegmentSeekController::targetFraction() const noexcept {
    if (durationMs_ <= 0) {
        return 0.0f;
    }
    return std::clamp(
        static_cast<float>(targetTimeMs()) / static_cast<float>(durationMs_),
        0.0f,
        1.0f
    );
}

std::vector<int> SegmentSeekController::priorityThumbnailSegments(int radius) const {
    const int maxSeg = std::max(0, totalSegments() - 1);
    const int center = scrubbing_ ? targetSegment_ : currentPlaybackSegment();

    std::vector<int> result;
    result.reserve(static_cast<std::size_t>(radius * 2 + 1));
    result.push_back(std::clamp(center, 0, maxSeg));
    for (int d = 1; d <= radius; ++d) {
        if (center + d <= maxSeg) {
            result.push_back(center + d);
        }
        if (center - d >= 0) {
            result.push_back(center - d);
        }
    }
    return result;
}

std::string SegmentSeekController::formatTimestamp(std::int64_t ms) {
    if (ms < 0) {
        ms = 0;
    }
    const std::int64_t totalSec = ms / 1000;
    const std::int64_t hours = totalSec / 3600;
    const std::int64_t minutes = (totalSec % 3600) / 60;
    const std::int64_t seconds = totalSec % 60;

    char buf[32] {};
    if (hours > 0) {
        std::snprintf(
            buf,
            sizeof(buf),
            "%lld:%02lld:%02lld",
            static_cast<long long>(hours),
            static_cast<long long>(minutes),
            static_cast<long long>(seconds)
        );
    } else {
        std::snprintf(
            buf,
            sizeof(buf),
            "%02lld:%02lld",
            static_cast<long long>(minutes),
            static_cast<long long>(seconds)
        );
    }
    return buf;
}

std::string SegmentSeekController::formatSignedDelta(std::int64_t deltaMs) {
    const char sign = deltaMs >= 0 ? '+' : '-';
    const std::int64_t absMs = std::llabs(deltaMs);
    return std::string(1, sign) + formatTimestamp(absMs);
}

// -----------------------------------------------------------------------------
// SeekRepeatGate
// -----------------------------------------------------------------------------
SeekRepeatGate::SpeedSpec SeekRepeatGate::speedForHoldTime(float heldSec) const noexcept {
    // Progressive incremental acceleration while holding seek (always aligned to 10s segments):
    //   0.0s .. 1.2s : 1 segment (10s)  every ~0.16s  (~1m/sec)
    //   1.2s .. 2.6s : 2 segments (20s) every ~0.13s  (~2.5m/sec)
    //   2.6s .. 4.2s : 3 segments (30s) every ~0.11s  (~4.5m/sec)
    //   4.2s .. 6.2s : 6 segments (1m)  every ~0.10s  (~10m/sec)
    //   6.2s+        : 12 segments (2m) every ~0.09s  (~22m/sec)
    const float base = std::max(0.05f, config_.repeatIntervalSec);
    if (heldSec >= 6.2f) {
        return { std::min(base, 0.09f), 12 };
    }
    if (heldSec >= 4.2f) {
        return { std::min(base, 0.10f), 6 };
    }
    if (heldSec >= 2.6f) {
        return { std::min(base, 0.11f), 3 };
    }
    if (heldSec >= 1.2f) {
        return { std::min(base, 0.13f), 2 };
    }
    return { base, 1 };
}

int SeekRepeatGate::currentStepSegments() const noexcept {
    if (!isAnyHeld()) {
        return 1;
    }
    return speedForHoldTime(totalHoldSec_).segmentsPerStep;
}

float SeekRepeatGate::autoCommitRemainingSec() const noexcept {
    if (!pendingAutoCommit_ || isAnyHeld()) {
        return 0.0f;
    }
    return std::max(0.0f, config_.autoCommitDelaySec - idleSinceReleaseSec_);
}

void SeekRepeatGate::armAutoCommit() noexcept {
    if (!isAnyHeld()) {
        pendingAutoCommit_ = true;
        idleSinceReleaseSec_ = 0.0f;
    }
}

void SeekRepeatGate::clearAutoCommit() noexcept {
    pendingAutoCommit_ = false;
    idleSinceReleaseSec_ = 0.0f;
}

bool SeekRepeatGate::onPhysicalDirection(
    int direction,
    bool pressed,
    SegmentSeekController& seek
) {
    if (direction == 0) {
        return false;
    }
    const bool isRight = (direction > 0);
    bool& targetHeld = isRight ? rightHeld_ : leftHeld_;

    if (pressed) {
        // Ignore redundant press events if already physically held (hard defense against repeat floods).
        if (targetHeld) {
            return false;
        }
        targetHeld = true;
        activeDir_ = isRight ? 1 : -1;
        stepTimer_ = 0.0f;
        totalHoldSec_ = 0.0f;
        repeating_ = false;
        // Never commit while actively seeking!
        pendingAutoCommit_ = false;
        idleSinceReleaseSec_ = 0.0f;
        seek.stepSegment(activeDir_);
        return true;
    }

    // Physical release: IMMEDIATELY clear held flag and reset acceleration so ZERO queued steps remain.
    targetHeld = false;
    if ((isRight && activeDir_ > 0) || (!isRight && activeDir_ < 0)) {
        if (leftHeld_) {
            activeDir_ = -1;
        } else if (rightHeld_) {
            activeDir_ = 1;
        } else {
            activeDir_ = 0;
        }
        stepTimer_ = 0.0f;
        totalHoldSec_ = 0.0f;
        repeating_ = false;
    }

    // Once all seek buttons are released while scrubbing, start the brief settle timer to auto-commit.
    if (!isAnyHeld() && seek.isScrubbing()) {
        pendingAutoCommit_ = true;
        idleSinceReleaseSec_ = 0.0f;
    }
    return false;
}

SeekRepeatGate::TickResult SeekRepeatGate::tickWithAutoCommit(
    float dtSeconds,
    SegmentSeekController& seek
) {
    TickResult result;
    if (dtSeconds <= 0.0f) {
        return result;
    }

    // Clamp dt so a slow network frame can NEVER cause burst catch-up seeks or skip tiers.
    const float safeDt = std::min(dtSeconds, config_.maxFrameDtSec);

    if (activeDir_ != 0 && (leftHeld_ || rightHeld_)) {
        pendingAutoCommit_ = false;
        idleSinceReleaseSec_ = 0.0f;
        totalHoldSec_ += safeDt;
        stepTimer_ += safeDt;

        const auto speed = speedForHoldTime(totalHoldSec_);
        const float threshold = repeating_ ? speed.intervalSec : config_.initialHoldDelaySec;
        if (stepTimer_ >= threshold) {
            // Reset completely to 0 (no carry-over burst!) and emit strictly ONE step this frame.
            stepTimer_ = 0.0f;
            repeating_ = true;
            seek.stepSegment(activeDir_ * speed.segmentsPerStep);
            result.stepped = true;
        }
        return result;
    }

    stepTimer_ = 0.0f;
    totalHoldSec_ = 0.0f;
    repeating_ = false;

    if (!seek.isScrubbing()) {
        pendingAutoCommit_ = false;
        idleSinceReleaseSec_ = 0.0f;
        return result;
    }

    if (pendingAutoCommit_) {
        idleSinceReleaseSec_ += safeDt;
        if (idleSinceReleaseSec_ >= config_.autoCommitDelaySec) {
            pendingAutoCommit_ = false;
            idleSinceReleaseSec_ = 0.0f;
            result.autoCommittedMs = seek.commitSeek();
        }
    }
    return result;
}

bool SeekRepeatGate::tick(float dtSeconds, SegmentSeekController& seek) {
    return tickWithAutoCommit(dtSeconds, seek).stepped;
}

void SeekRepeatGate::releaseAll() noexcept {
    leftHeld_ = false;
    rightHeld_ = false;
    activeDir_ = 0;
    stepTimer_ = 0.0f;
    totalHoldSec_ = 0.0f;
    repeating_ = false;
    pendingAutoCommit_ = false;
    idleSinceReleaseSec_ = 0.0f;
}

} // namespace movieblast::core
