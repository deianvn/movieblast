#include "TestHarness.hpp"

#include "core/SegmentSeekController.hpp"
#include "core/RemoteSeekMode.hpp"

namespace {

using namespace movieblast::core;

void testTenSecondSegmentSnappingAndDeferredCommit() {
    SegmentSeekController seek(10000);
    seek.reset(305000, 14000); // 5m05s movie, currently playing at 00:14
    MB_REQUIRE(!seek.isScrubbing(), "Not scrubbing initially");
    MB_REQUIRE(seek.totalSegments() == 31, "305s -> 31 segments (0:00..5:00)");

    // First forward press from 00:14 snaps cleanly to 00:20 (segment 2)
    seek.stepSegment(+1);
    MB_REQUIRE(seek.isScrubbing(), "Entered scrubbing mode");
    MB_REQUIRE(seek.targetSegment() == 2 && seek.targetTimeMs() == 20000, "Snapped to 00:20");
    MB_REQUIRE(seek.playbackTimeMs() == 14000, "Playback time untouched while scrubbing");

    // Step forward 3 more segments -> 00:50
    seek.stepSegment(+1);
    seek.stepSegment(+1);
    seek.stepSegment(+1);
    MB_REQUIRE(seek.targetSegment() == 5 && seek.targetTimeMs() == 50000, "Stepped to 00:50");
    MB_REQUIRE(SegmentSeekController::formatTimestamp(seek.targetTimeMs()) == "00:50", "Format 00:50");
    MB_REQUIRE(SegmentSeekController::formatSignedDelta(seek.scrubDeltaMs()) == "+00:36", "Delta +00:36");

    // Playback progress updates arriving from background player must NOT clobber targetSegment
    seek.setPlaybackProgress(16000, 305000);
    MB_REQUIRE(seek.targetSegment() == 5, "Scrub target preserved while playback advances");

    // Priority thumbnails put targetSegment first, then neighbors
    const auto prio = seek.priorityThumbnailSegments(2);
    MB_REQUIRE(prio.size() == 5 && prio[0] == 5 && prio[1] == 6 && prio[2] == 4, "Priority order centered on target");

    // Commit returns chosen 10s timestamp ONCE and exits scrubbing mode
    const auto committed = seek.commitSeek();
    MB_REQUIRE(committed.has_value() && *committed == 50000, "Committed seek at 50000ms");
    MB_REQUIRE(!seek.isScrubbing(), "Exited scrubbing after commit");
    MB_REQUIRE(!seek.commitSeek().has_value(), "Second commit is a no-op");

    // Backward snap from 00:26 snaps to 00:20; from 00:21 snaps to 00:10
    seek.setPlaybackProgress(26000, 305000);
    seek.stepSegment(-1);
    MB_REQUIRE(seek.targetTimeMs() == 20000, "From 00:26 backward snaps to 00:20");
    seek.cancelScrub();
    MB_REQUIRE(!seek.isScrubbing(), "Cancel scrub exits without seeking");

    seek.setPlaybackProgress(21000, 305000);
    seek.stepSegment(-1);
    MB_REQUIRE(seek.targetTimeMs() == 10000, "From 00:21 backward jumps to 00:10");
}

void testZeroOvershootRemoteSeekRepeatGate() {
    SegmentSeekController seek(10000);
    seek.reset(3600000, 0); // 1-hour movie

    SeekRepeatGate::Config cfg;
    cfg.initialHoldDelaySec = 0.30f;
    cfg.repeatIntervalSec = 0.15f;
    cfg.maxFrameDtSec = 0.05f;
    SeekRepeatGate gate(cfg);

    // Physical Right press -> steps strictly 1 segment immediately (0:00 -> 0:10)
    MB_REQUIRE(gate.onPhysicalDirection(+1, true, seek), "Initial press emits 1 step");
    MB_REQUIRE(seek.targetSegment() == 1, "Target is segment 1");

    // Simulate OS key-repeat flood (50 redundant pressed=true events) -> MUST emit ZERO steps!
    for (int i = 0; i < 50; ++i) {
        MB_REQUIRE(!gate.onPhysicalDirection(+1, true, seek), "Duplicate press while held ignored");
    }
    MB_REQUIRE(seek.targetSegment() == 1, "OS repeat flood did not advance segment");

    // Simulate a huge 4-second slow-network stall in a single frame -> clamped dt, NEVER rushes to end!
    gate.tick(4.0f, seek);
    MB_REQUIRE(seek.targetSegment() <= 2, "Slow network stall cannot burst to end of file");

    // Hold cleanly across normal 16ms frames until repeat triggers once
    int steps = 0;
    for (int f = 0; f < 30; ++f) {
        if (gate.tick(0.016f, seek)) ++steps;
    }
    MB_REQUIRE(steps >= 1 && steps <= 3, "Controlled steady stepping while held");
    const int segAtRelease = seek.targetSegment();

    // Release Right button -> INSTANT stop! Zero steps on subsequent frames!
    gate.onPhysicalDirection(+1, false, seek);
    MB_REQUIRE(!gate.isAnyHeld(), "No button held after release");
    for (int f = 0; f < 60; ++f) {
        MB_REQUIRE(!gate.tick(0.05f, seek), "Zero seek steps after button release");
    }
    MB_REQUIRE(seek.targetSegment() == segAtRelease, "Zero overshoot after release");
}

void testIncrementalSeekSpeedAccelerationAndAutoCommit() {
    SegmentSeekController seek(10000);
    seek.reset(7200000, 0); // 2-hour movie

    SeekRepeatGate::Config cfg;
    cfg.initialHoldDelaySec = 0.28f;
    cfg.repeatIntervalSec = 0.16f;
    cfg.maxFrameDtSec = 0.05f;
    cfg.autoCommitDelaySec = 0.55f;
    SeekRepeatGate gate(cfg);

    // Physical Right press starts at 1x (10s)
    MB_REQUIRE(gate.onPhysicalDirection(+1, true, seek), "Press emits initial 10s step");
    MB_REQUIRE(seek.targetSegment() == 1, "At 00:10");
    MB_REQUIRE(gate.currentStepSegments() == 1, "Starts at 1x (10s/step)");

    // Tick continuously while held across 6.5 seconds (in 25ms frames):
    // Verify acceleration climbs cleanly through 1x -> 2x -> 3x -> 6x -> 12x AND NEVER auto-commits while held!
    bool saw2x = false, saw3x = false, saw6x = false, saw12x = false;
    int prevSeg = seek.targetSegment();
    for (int f = 0; f < 260; ++f) { // 260 * 0.025s = 6.5s
        const auto res = gate.tickWithAutoCommit(0.025f, seek);
        MB_REQUIRE(!res.autoCommittedMs.has_value(), "NEVER auto-commits while seek button is still held");
        if (res.stepped) {
            const int delta = seek.targetSegment() - prevSeg;
            if (delta == 2) saw2x = true;
            if (delta == 3) saw3x = true;
            if (delta == 6) saw6x = true;
            if (delta == 12) saw12x = true;
            prevSeg = seek.targetSegment();
        }
    }
    MB_REQUIRE(saw2x && saw3x && saw6x && saw12x, "Smoothly accelerated through 20s, 30s, 1m, 2m steps while held");
    const int segBeforeRelease = seek.targetSegment();

    // Release button -> speed resets instantly, ZERO extra segments after release!
    gate.onPhysicalDirection(+1, false, seek);
    MB_REQUIRE(!gate.isAnyHeld(), "Released cleanly");
    MB_REQUIRE(gate.currentStepSegments() == 1, "Acceleration reset immediately on release");
    MB_REQUIRE(gate.isAutoCommitPending(), "Auto-commit countdown armed after release");

    // Tick 0.30s (less than 0.55s settle) -> NOT committed yet, and ZERO overshoot!
    for (int f = 0; f < 12; ++f) {
        const auto res = gate.tickWithAutoCommit(0.025f, seek);
        MB_REQUIRE(!res.stepped, "Zero overshoot after release");
        MB_REQUIRE(!res.autoCommittedMs.has_value(), "Not prematurely committed before settle delay");
    }
    MB_REQUIRE(seek.targetSegment() == segBeforeRelease, "Exact segment preserved while settling");

    // Quick fine-tune tap (+10s) during settle window resets auto-commit countdown!
    gate.onPhysicalDirection(+1, true, seek);
    gate.onPhysicalDirection(+1, false, seek);
    const int finalTargetSeg = segBeforeRelease + 1;
    MB_REQUIRE(seek.targetSegment() == finalTargetSeg, "Fine-tune +10s applied cleanly");

    // Tick past settle window (0.60s) -> automatically commits EXACTLY ONCE without pressing Enter!
    std::optional<std::int64_t> committed;
    int commitCount = 0;
    for (int f = 0; f < 30; ++f) {
        const auto res = gate.tickWithAutoCommit(0.025f, seek);
        MB_REQUIRE(!res.stepped, "No stray steps during settle");
        if (res.autoCommittedMs.has_value()) {
            committed = res.autoCommittedMs;
            ++commitCount;
        }
    }
    MB_REQUIRE(commitCount == 1, "Auto-committed exactly once after finishing seek");
    MB_REQUIRE(
        committed.has_value() && *committed == static_cast<std::int64_t>(finalTargetSeg) * 10000,
        "Auto-committed to exact final 10-second segment timestamp"
    );
    MB_REQUIRE(!seek.isScrubbing(), "Exited scrubbing mode cleanly after auto-commit");
}

void testCecRapidClicksAccelerateAndResetForFineAdjustment() {
    CecSeekStepper stepper;
    constexpr int expected[] = { 1, 1, 3, 6, 30, 30, 30 };
    std::uint64_t time = 1000;
    for (const int step : expected) {
        MB_REQUIRE(stepper.stepForPress(+1, time) == step, "Compatibility steps follow 10, 10, 30, 60, 300s max pattern");
        time += 150;
    }
    MB_REQUIRE(stepper.stepForPress(-1, time) == 1, "Reversing direction restores 10-second precision");
    MB_REQUIRE(stepper.stepForPress(-1, time + 100) == 1, "Second reverse click remains 10 seconds");
    MB_REQUIRE(stepper.stepForPress(-1, time + 200) == 3, "Third reverse click advances to 30 seconds");
    MB_REQUIRE(stepper.stepForPress(-1, time + 300) == 6, "Fourth reverse click advances to 60 seconds");
    MB_REQUIRE(stepper.stepForPress(-1, time + 400) == 30, "Fifth reverse click reaches 300-second max");
    MB_REQUIRE(stepper.stepForPress(-1, time + 500) == 30, "Further clicks stay capped at 300 seconds");
    MB_REQUIRE(stepper.nextStep(time + 1300) == 30, "An 800ms gap keeps the accelerated next step");
    MB_REQUIRE(stepper.stepForPress(-1, time + 1300) == 30, "An 800ms pause still keeps accelerated seeking active");
    MB_REQUIRE(stepper.nextStep(time + 2350) == 1, "A pause over 1 second shows the fine 10-second next step");
    MB_REQUIRE(stepper.stepForPress(-1, time + 2350) == 1, "A pause over 1 second resets acceleration to 10 seconds");
    stepper.reset();
    MB_REQUIRE(stepper.stepForPress(+1, time + 2450) == 1, "A new seek session starts at 10 seconds");
}

void runAll() {
    testCecRapidClicksAccelerateAndResetForFineAdjustment();
    testTenSecondSegmentSnappingAndDeferredCommit();
    testZeroOvershootRemoteSeekRepeatGate();
    testIncrementalSeekSpeedAccelerationAndAutoCommit();
}

} // namespace

int main() {
    return movieblast::test::runTestSuite("SeekControllerTests", &runAll);
}
