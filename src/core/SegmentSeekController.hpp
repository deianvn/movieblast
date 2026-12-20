#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace movieblast::core {

// Netflix-style 10-second segment scrubber.
// Stepping Left/Right NEVER waits on the network or sends a seek to the media engine.
// The user browses discrete 10-second segments (with asynchronous preview thumbnails)
// and commits a single fast seek automatically once seeking finishes.
class SegmentSeekController {
public:
    static constexpr std::int64_t kDefaultSegmentMs = 10000; // 10 seconds

    explicit SegmentSeekController(std::int64_t segmentDurationMs = kDefaultSegmentMs);

    void reset(std::int64_t durationMs, std::int64_t initialPlaybackMs = 0);
    void setPlaybackProgress(std::int64_t playbackMs, std::int64_t durationMs);

    // Enters scrubbing mode (if not already) and moves by `deltaSegments` (e.g. -1, +1, +3, -6)
    // discrete 10-second segments. Never blocks or triggers media I/O.
    void stepSegment(int deltaSegments);

    // Jump directly to a specific 10-second segment index (e.g. clicking on timeline bar).
    void selectSegment(int segmentIndex);

    // Commits the chosen 10-second segment and exits scrubbing mode, returning the target timestamp
    // in milliseconds so the player executes a single seek.
    std::optional<std::int64_t> commitSeek();

    // Cancels scrubbing without seeking; playback continues uninterrupted.
    void cancelScrub();

    bool isScrubbing() const noexcept { return scrubbing_; }
    std::int64_t segmentDurationMs() const noexcept { return segmentMs_; }
    std::int64_t durationMs() const noexcept { return durationMs_; }
    std::int64_t playbackTimeMs() const noexcept { return playbackMs_; }

    int totalSegments() const noexcept;
    int currentPlaybackSegment() const noexcept;
    int targetSegment() const noexcept { return targetSegment_; }
    std::int64_t targetTimeMs() const noexcept;
    std::int64_t displayTimeMs() const noexcept { return scrubbing_ ? targetTimeMs() : playbackMs_; }
    std::int64_t scrubDeltaMs() const noexcept { return targetTimeMs() - playbackMs_; }

    // Normalized [0, 1] positions for timeline rendering.
    float playbackFraction() const noexcept;
    float targetFraction() const noexcept;

    // Ordered list of segment indices around the active position for thumbnail prefetch priority.
    std::vector<int> priorityThumbnailSegments(int radius = 3) const;

    static std::string formatTimestamp(std::int64_t ms);
    static std::string formatSignedDelta(std::int64_t deltaMs);

private:
    int clampSegment(int idx) const noexcept;

    std::int64_t segmentMs_ { kDefaultSegmentMs };
    std::int64_t durationMs_ { 0 };
    std::int64_t playbackMs_ { 0 };
    bool scrubbing_ { false };
    int targetSegment_ { 0 };
};

// Zero-overshoot remote/gamepad/keyboard repeat gate with incremental hold acceleration
// and automatic seek commit after finishing seeking (no Enter required).
//
// - Completely ignores OS key-repeat flood events and tracks ONLY live physical held state.
// - Holding Left/Right smoothly accelerates step size and cadence over hold time (10s -> 20s ->
//   30s -> 1m -> 2m per step, always aligned to 10-second segment boundaries).
// - Releasing the button IMMEDIATELY stops stepping and resets acceleration (zero overshoot).
// - Once released and idle for `autoCommitDelaySec`, commits a single seek automatically.
// - Frame dt is clamped (`<= maxFrameDtSec`) so slow network stalls can NEVER cause burst seeks.
class SeekRepeatGate {
public:
    struct Config {
        float initialHoldDelaySec { 0.28f };
        float repeatIntervalSec { 0.16f };
        float maxFrameDtSec { 0.05f };
        float autoCommitDelaySec { 0.55f };
    };

    struct TickResult {
        bool stepped { false };
        std::optional<std::int64_t> autoCommittedMs;
    };

    SeekRepeatGate() = default;
    explicit SeekRepeatGate(Config cfg) : config_(cfg) {}

    // Call ONLY on genuine physical press/release transitions (NEVER on OS key-repeat events).
    // direction: -1 (Left/Rewind) or +1 (Right/Forward).
    // Returns true if a segment step was emitted immediately.
    bool onPhysicalDirection(int direction, bool pressed, SegmentSeekController& seek);

    // Arms (or resets) the auto-commit countdown after a non-key scrub (e.g. timeline bar click).
    void armAutoCommit() noexcept;

    // Cancels any pending auto-commit (e.g. user pressed Back to cancel or manually committed).
    void clearAutoCommit() noexcept;

    // Call once per frame with elapsed time.
    // Advances incremental hold stepping while physically held (max 1 step/frame), OR advances
    // the post-release settle countdown and returns autoCommittedMs when finished seeking.
    TickResult tickWithAutoCommit(float dtSeconds, SegmentSeekController& seek);

    // Backwards-compatible wrapper returning whether a hold-repeat step occurred on this frame.
    bool tick(float dtSeconds, SegmentSeekController& seek);

    // Immediately cancels any held state and pending auto-commit (e.g. focus lost / overlay).
    void releaseAll() noexcept;

    bool isLeftHeld() const noexcept { return leftHeld_; }
    bool isRightHeld() const noexcept { return rightHeld_; }
    bool isAnyHeld() const noexcept { return leftHeld_ || rightHeld_; }
    int activeDirection() const noexcept { return activeDir_; }

    // Current incremental step multiplier (1 = 10s, 2 = 20s, 3 = 30s, 6 = 1m, 12 = 2m).
    int currentStepSegments() const noexcept;
    float holdDurationSec() const noexcept { return totalHoldSec_; }

    bool isAutoCommitPending() const noexcept { return pendingAutoCommit_ && !isAnyHeld(); }
    float autoCommitRemainingSec() const noexcept;

private:
    struct SpeedSpec {
        float intervalSec;
        int segmentsPerStep;
    };

    SpeedSpec speedForHoldTime(float heldSec) const noexcept;

    Config config_ {};
    bool leftHeld_ { false };
    bool rightHeld_ { false };
    int activeDir_ { 0 };
    float stepTimer_ { 0.0f };
    float totalHoldSec_ { 0.0f };
    bool repeating_ { false };

    bool pendingAutoCommit_ { false };
    float idleSinceReleaseSec_ { 0.0f };
};

} // namespace movieblast::core
