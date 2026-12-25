#include "TestHarness.hpp"
#include "SlowMediaBackend.hpp"
#include "media/AsyncMediaEngine.hpp"
#include "media/ThumbnailService.hpp"

namespace {
using namespace movieblast::media;
using namespace movieblast::test;
using namespace std::chrono_literals;

void testSlowOpenDoesNotBlockControlsAndSupersededSourcesDoNotPublish() {
    const auto control = std::make_shared<SlowPlaybackControl>();
    control->open.block();
    AsyncMediaEngine engine([control](auto) { return std::make_unique<SlowMediaBackend>(control); });
    ReleasePlaybackGates cleanup { control };
    MB_REQUIRE(engine.openDirectUrl("test://first"), "Queue first source");
    MB_REQUIRE(waitFor([&] { return control->open.entered.load(); }), "Backend is deliberately stalled opening");
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < 100; ++i) {
        engine.seekToMs(i * 1000);
        engine.pause();
        engine.setVolume(27);
        (void)engine.currentTimeMs(); (void)engine.durationMs();
        (void)engine.audioTracks(); (void)engine.embeddedSubtitleTracks();
        engine.update();
    }
    engine.openDirectUrl("test://superseded");
    engine.openDirectUrl("test://latest");
    engine.seekToMs(50000);
    engine.pause();
    MB_REQUIRE(std::chrono::steady_clock::now() - start < 250ms,
               "Commands and status reads remain immediate while opening is blocked");
    control->open.release();
    MB_REQUIRE(waitFor([&] { return engine.state() == PlaybackState::Paused && engine.currentTimeMs() == 50000; }),
               "Latest source restores pending position and pause");
    {
        std::lock_guard lock(control->mutex);
        MB_REQUIRE(control->urls == std::vector<std::string>({ "test://first", "test://latest" }),
                   "Intermediate source requests are discarded");
    }
    MB_REQUIRE(engine.volume() == 27 && !control->wrongThread, "Backend calls stay on the playback worker");
}

void testBlockedSeekKeepsOnlyLatestTargetAndCloseDoesNotWait() {
    const auto control = std::make_shared<SlowPlaybackControl>();
    AsyncMediaEngine engine([control](auto) { return std::make_unique<SlowMediaBackend>(control); });
    ReleasePlaybackGates cleanup { control };
    engine.openDirectUrl("test://movie");
    MB_REQUIRE(waitFor([&] { return engine.state() == PlaybackState::Playing; }), "Open movie");
    control->seek.block();
    engine.seekToMs(10000);
    MB_REQUIRE(waitFor([&] { return control->seek.entered.load(); }), "Backend seek is blocked");
    const auto start = std::chrono::steady_clock::now();
    for (int i = 20; i <= 200; ++i) engine.seekToMs(i * 1000);
    MB_REQUIRE(engine.currentTimeMs() == 200000, "Timeline immediately exposes the latest requested position");
    MB_REQUIRE(std::chrono::steady_clock::now() - start < 250ms, "Seek requests never wait for playback");
    control->seek.release();
    MB_REQUIRE(waitFor([&] { std::lock_guard lock(control->mutex); return control->seeks.size() == 2; }), "Latest seek executes");
    {
        std::lock_guard lock(control->mutex);
        MB_REQUIRE(control->seeks == std::vector<std::int64_t>({ 10000, 200000 }), "Old seek targets never build up a backlog");
    }
    control->close.block();
    engine.close();
    MB_REQUIRE(waitFor([&] { return control->close.entered.load(); }), "Backend close is blocked");
    MB_REQUIRE(engine.state() == PlaybackState::Idle, "UI can close the player without waiting for the backend");
    engine.openDirectUrl("test://next");
    MB_REQUIRE(engine.state() == PlaybackState::Opening, "A new source can be queued while the old one closes");
    control->close.release();
    MB_REQUIRE(waitFor([&] { return engine.state() == PlaybackState::Playing && engine.currentTimeMs() == 0; }), "New source wins");
    MB_REQUIRE(!control->wrongThread && !control->seek.timedOut, "Worker isolation stayed intact");
}

void testPreviewRequestsReplaceStaleWorkAndStopIsNonblocking() {
    WorkerGate gate;
    gate.block();
    std::mutex decodedMutex;
    std::vector<int> decoded;
    ThumbnailService previews({}, false, [&](int segment, const auto&, auto) -> std::optional<ThumbnailImage> {
        if (segment == 0) gate.arrive();
        { std::lock_guard lock(decodedMutex); decoded.push_back(segment); }
        return ThumbnailImage { segment, 1, 1, { static_cast<std::uint8_t>(segment), 0, 0, 255 } };
    });
    struct Release { WorkerGate& gate; ~Release() { gate.release(); } } cleanup { gate };
    previews.openForDirectUrl("test://movie", "movie", 600000);
    MB_REQUIRE(waitFor([&] { return gate.entered.load(); }), "Preview decode is blocked");
    const auto start = std::chrono::steady_clock::now();
    for (int i = 1; i <= 100; ++i) previews.requestPrioritySegments({ i });
    MB_REQUIRE(!previews.getThumbnail(100) && std::chrono::steady_clock::now() - start < 250ms,
               "Preview requests and reads never wait for decoder work");
    gate.release();
    MB_REQUIRE(waitFor([&] { return previews.getThumbnail(100).has_value(); }), "Newest preview is decoded next");
    MB_REQUIRE(!previews.getThumbnail(0), "Canceled preview is not published");
    {
        std::lock_guard lock(decodedMutex);
        MB_REQUIRE(decoded == std::vector<int>({ 0, 100 }), "Intermediate preview jobs are discarded");
    }
    gate.block();
    previews.openForDirectUrl("test://old", "old", 600000);
    MB_REQUIRE(waitFor([&] { return gate.entered.load(); }), "Old source preview is blocked");
    const auto stopStart = std::chrono::steady_clock::now();
    previews.stop();
    previews.openForDirectUrl("test://new", "new", 600000);
    previews.requestPrioritySegments({ 200 });
    MB_REQUIRE(std::chrono::steady_clock::now() - stopStart < 250ms, "Switching sources never joins the preview worker");
    gate.release();
    MB_REQUIRE(waitFor([&] { return previews.getThumbnail(200).has_value(); }), "New source gets its preview");
    MB_REQUIRE(!previews.getThumbnail(0) && !previews.getThumbnail(100), "Old-source previews cannot leak into a new source");
}

void testPublishedVideoFramesRemainImmutable() {
    VideoFrameBuffer frames;
    std::uint64_t last = 0;
    const std::uint8_t first[] { 1, 2, 3, 255 }, second[] { 4, 5, 6, 255 };
    frames.publish(1, 1, first);
    const auto old = frames.acquireLatest(last);
    frames.publish(1, 1, second);
    const auto latest = frames.acquireLatest(last);
    frames.clear();
    MB_REQUIRE(old && latest && old->rgbaPixels[0] == 1 && latest->rgbaPixels[0] == 4,
               "Decoded frames can be read without locking the decoder or copying on the UI thread");
    MB_REQUIRE(!frames.acquireLatest(last), "Clear removes the published frame without invalidating existing readers");
}

void testNativeVideoOutputFollowsPlaybackAndClose() {
    const auto control = std::make_shared<SlowPlaybackControl>();
    control->nativeVideo = true;
    AsyncMediaEngine engine([control](auto) { return std::make_unique<SlowMediaBackend>(control); });
    ReleasePlaybackGates cleanup {control};
    engine.openDirectUrl("test://native");
    MB_REQUIRE(waitFor([&] { return engine.usesNativeVideoOutput(); }),
               "Native output must be visible to the UI without querying the playback thread");
    engine.pause();
    MB_REQUIRE(waitFor([&] { return engine.state() == PlaybackState::Paused; }) && engine.usesNativeVideoOutput(),
               "Pausing must keep the native video visible beneath the controls");
    control->close.block();
    engine.close();
    MB_REQUIRE(!engine.usesNativeVideoOutput(), "Closing must restore an opaque UI before backend teardown completes");
    MB_REQUIRE(!control->wrongThread, "Native output queries must stay on the playback worker");
}

void runAll() {
    testSlowOpenDoesNotBlockControlsAndSupersededSourcesDoNotPublish();
    testBlockedSeekKeepsOnlyLatestTargetAndCloseDoesNotWait();
    testPreviewRequestsReplaceStaleWorkAndStopIsNonblocking();
    testPublishedVideoFramesRemainImmutable();
    testNativeVideoOutputFollowsPlaybackAndClose();
}
}

int main() { return movieblast::test::runTestSuite("AsyncMediaEngineTests", &runAll); }
