#include "TestHarness.hpp"

#include "media/MockMediaEngine.hpp"
#include "subtitles/SubtitleRenderer.hpp"
#include "ui/MovieBlastApp.hpp"

#include <kitfs/kitfs.hpp>

#include <chrono>
#include <filesystem>
#include <map>
#include <thread>
#include <unordered_set>
#include <vector>

namespace {

using namespace movieblast::media;
using namespace movieblast::platform;
using namespace movieblast::subtitles;
using namespace movieblast::ui;

class MockSmbMovieBackend final : public kitfs::VfsBackend {
public:
    MockSmbMovieBackend() {
        files_["/Movies/Matrix.mkv"] = { 'M', 'K', 'V', 'D', 'A', 'T', 'A' };
        // CP1253 Greek sidecar subtitle "Καλώς ήρθατε!" at 00:00:38 .. 00:00:45
        std::string hdr = "1\r\n00:00:38,000 --> 00:00:45,000\r\n";
        std::vector<std::uint8_t> sub(hdr.begin(), hdr.end());
        // Κ=CA α=E1 λ=EB ώ=FE ς=F2 ' '=20 ή=DE ρ=F1 θ=E8 α=E1 τ=F4 ε=E5 !=21
        const std::uint8_t greek[] = { 0xCA, 0xE1, 0xEB, 0xFE, 0xF2, 0x20, 0xDE, 0xF1, 0xE8, 0xE1, 0xF4, 0xE5, 0x21, '\r', '\n' };
        sub.insert(sub.end(), std::begin(greek), std::end(greek));
        files_["/Movies/Matrix.el.srt"] = std::move(sub);

        // Additional movies for testing per-movie prefs & external vs internal subtitle rules
        files_["/Movies/OtherWithExt.mkv"] = { 'M', 'K', 'V', '2' };
        std::string engSub = "1\r\n00:00:01,000 --> 00:00:10,000\r\nHello world!\r\n";
        files_["/Movies/OtherWithExt.srt"] = std::vector<std::uint8_t>(engSub.begin(), engSub.end());

        // No external sidecar subtitle for InternalOnly.mkv!
        files_["/Movies/InternalOnly.mkv"] = { 'M', 'K', 'V', '3' };
    }

    std::string name() const override { return "smb"; }
    kitfs::BackendCapabilities capabilities() const noexcept override {
        kitfs::BackendCapabilities caps;
        caps.requiresConnection = true;
        return caps;
    }
    bool buffersWritesUntilClose() const noexcept override { return false; }

    kitfs::Result<void> connect(
        const kitfs::Uri& endpoint,
        const std::optional<kitfs::Credentials>& creds
    ) override {
        if (!creds.has_value() || creds->username != "tv" || creds->password != "pass") {
            return kitfs::Error::make(kitfs::ErrorCode::AuthRequired, "SMB login required");
        }
        connected_.insert(endpoint.endpointKey());
        return kitfs::Result<void>::success();
    }
    void disconnect(const std::string& key) override { connected_.erase(key); }
    bool isConnected(const std::string& key) const override { return connected_.count(key) > 0; }

    kitfs::Result<std::vector<kitfs::Entry>> list(
        const kitfs::Uri& directory,
        const std::optional<kitfs::Credentials>& creds
    ) override {
        if (!creds.has_value() || creds->username != "tv" || creds->password != "pass") {
            return kitfs::Error::make(kitfs::ErrorCode::AuthRequired, "SMB login required");
        }
        std::vector<kitfs::Entry> out;
        if (directory.path() == "/" || directory.smbShare().empty()) {
            kitfs::Entry share;
            share.name = "Movies";
            share.uri = directory.withoutCredentials().withPath("/Movies").toString(false);
            share.type = kitfs::EntryType::Directory;
            out.push_back(std::move(share));
            return out;
        }
        if (directory.path() == "/Movies") {
            for (const auto& [p, bytes] : files_) {
                kitfs::Entry e;
                e.name = p.substr(std::string("/Movies/").size());
                e.uri = directory.withoutCredentials().withPath(p).toString(false);
                e.type = kitfs::EntryType::File;
                e.size = bytes.size();
                out.push_back(std::move(e));
            }
        }
        return out;
    }

    kitfs::Result<kitfs::Entry> stat(
        const kitfs::Uri& target,
        const std::optional<kitfs::Credentials>& creds
    ) override {
        if (!creds.has_value() || creds->username != "tv" || creds->password != "pass") {
            return kitfs::Error::make(kitfs::ErrorCode::AuthRequired, "SMB login required");
        }
        if (target.path() == "/" || target.path() == "/Movies") {
            kitfs::Entry e;
            e.name = target.smbShare().empty() ? target.host() : "Movies";
            e.uri = target.withoutCredentials().toString(false);
            e.type = kitfs::EntryType::Directory;
            return e;
        }
        if (const auto it = files_.find(target.path()); it != files_.end()) {
            kitfs::Entry e;
            e.name = target.filename();
            e.uri = target.withoutCredentials().toString(false);
            e.type = kitfs::EntryType::File;
            e.size = it->second.size();
            return e;
        }
        return kitfs::Error::make(kitfs::ErrorCode::NotFound, "Not found");
    }

    kitfs::Result<std::unique_ptr<kitfs::InputStream>> openRead(
        const kitfs::Uri& target,
        const std::optional<kitfs::Credentials>& creds
    ) override {
        if (!creds.has_value() || creds->username != "tv" || creds->password != "pass") {
            return kitfs::Error::make(kitfs::ErrorCode::AuthRequired, "SMB login required");
        }
        const auto it = files_.find(target.path());
        if (it == files_.end()) return kitfs::Error::make(kitfs::ErrorCode::NotFound, "Not found");
        return std::unique_ptr<kitfs::InputStream>(new kitfs::MemoryInputStream(it->second));
    }

    kitfs::Result<std::unique_ptr<kitfs::OutputStream>> openWrite(
        const kitfs::Uri&, kitfs::WriteMode, const std::optional<kitfs::Credentials>&
    ) override {
        return kitfs::Error::make(kitfs::ErrorCode::UnsupportedOperation, "Read-only");
    }
    kitfs::Result<void> mkdir(const kitfs::Uri&, const std::optional<kitfs::Credentials>&) override {
        return kitfs::Result<void>::success();
    }
    kitfs::Result<void> remove(const kitfs::Uri&, bool, const std::optional<kitfs::Credentials>&) override {
        return kitfs::Result<void>::success();
    }
    kitfs::Result<void> rename(
        const kitfs::Uri&, const kitfs::Uri&, const std::optional<kitfs::Credentials>&
    ) override {
        return kitfs::Result<void>::success();
    }

private:
    std::unordered_set<std::string> connected_;
    std::map<std::string, std::vector<std::uint8_t>> files_;
};

void testEndToEndSmbRegisterBrowseNetflixSeekAndGreekSubtitles() {
    const auto dataDir = std::filesystem::temp_directory_path() / "movieblast_app_integration_test";
    std::filesystem::remove_all(dataDir);

    LaunchOptions opts;
    opts.dataDirOverride = dataDir;
    opts.hidden = true;
    opts.useMockEngine = true;

    MovieBlastApp app;
    std::string err;
    MB_REQUIRE(app.initialize(opts, &err), "Init MovieBlastApp: " + err);
    MB_REQUIRE(app.currentScreen() == AppScreen::Browser, "Starts on KitFS Browser");

    auto mockSmb = std::make_shared<MockSmbMovieBackend>();
    app.fileSystem().registerBackend("smb", mockSmb);

    // 1. Register SMB server directly from KitFS Browser's "+ Add Source" row
    int addIdx = -1;
    const auto& srcRows = app.browserController()->rows();
    for (int i = 0; i < static_cast<int>(srcRows.size()); ++i) {
        if (srcRows[static_cast<std::size_t>(i)].kind == kitfs::ui::BrowserRow::Kind::AddSourceAction) {
            addIdx = i;
            break;
        }
    }
    MB_REQUIRE(addIdx >= 0, "Add Source row visible in MovieBlast KitFS browser");
    app.browserController()->activateFileRow(addIdx);
    MB_REQUIRE(app.isAddSourceModalOpen(), "Add Source modal opened");
    app.renderSingleFrame();

    // Type Windows-style SMB path + optional user/pass -> Save Login (ON by default) -> Filename Enc -> Add & Browse
    for (char c : std::string("\\\\192.168.1.50\\Movies")) app.dispatchTextChar(c);
    app.dispatchCommand(UiCommand::Down); // User
    for (char c : std::string("tv")) app.dispatchTextChar(c);
    app.dispatchCommand(UiCommand::Down); // Pass
    for (char c : std::string("pass")) app.dispatchTextChar(c);
    app.dispatchCommand(UiCommand::Down); // Domain (skip)
    app.dispatchCommand(UiCommand::Down); // Save Login (ON by default)
    app.dispatchCommand(UiCommand::Down); // Filename Enc (App Default)
    app.dispatchCommand(UiCommand::Down); // ADD & BROWSE
    app.dispatchCommand(UiCommand::Confirm);

    MB_REQUIRE(!app.isAddSourceModalOpen(), "Modal closed cleanly");
    MB_REQUIRE(
        app.browserController()->currentDirectory().toString(false) == "smb://192.168.1.50/Movies",
        "Immediately browsed new SMB share"
    );

    // 2. Open Matrix.mkv -> launches Player & auto-loads CP1253 Greek Matrix.el.srt!
    int movieIdx = -1;
    for (int i = 0; i < static_cast<int>(app.browserController()->rows().size()); ++i) {
        if (app.browserController()->rows()[static_cast<std::size_t>(i)].label == "Matrix.mkv") {
            movieIdx = i;
            break;
        }
    }
    MB_REQUIRE(movieIdx >= 0, "Matrix.mkv visible on SMB share");
    app.browserController()->activateFileRow(movieIdx);
    MB_REQUIRE(app.currentScreen() == AppScreen::Player, "Transitioned directly to Player");
    MB_REQUIRE(app.activeExternalSubtitle().has_value(), "Auto-discovered Matrix.el.srt sidecar");
    MB_REQUIRE(
        app.activeExternalSubtitle()->resolvedEncoding == SubtitleEncoding::Cp1253,
        "Auto-detected CP1253 Greek encoding"
    );
    MB_REQUIRE(
        app.activeExternalSubtitle()->textAtMs(40000) == "Καλώς ήρθατε!",
        "Decoded Greek CP1253 subtitle cleanly"
    );

#if defined(__APPLE__)
    const auto rendered = renderSubtitleUtf8("Καλώς ήρθατε!", 1000, 38.0f);
    MB_REQUIRE(!rendered.empty() && rendered.width > 50 && rendered.height > 20, "CoreText rendered Greek UTF-8 bitmap");
#endif

    // 3. Netflix-style 10-second seeking with auto-commit (no Enter needed!):
    // Step 4 segments (00:40) -> ZERO seeks while stepping!
    auto* mockEng = dynamic_cast<MockMediaEngine*>(app.mediaEngine());
    MB_REQUIRE(mockEng != nullptr, "MockMediaEngine active");

    for (int step = 0; step < 4; ++step) {
        app.dispatchSeekEdge(+1, true);
        app.dispatchSeekEdge(+1, false);
    }
    MB_REQUIRE(app.seekController().isScrubbing(), "In scrubbing mode");
    MB_REQUIRE(app.seekController().targetTimeMs() == 40000, "Target segment is 00:40");
    MB_REQUIRE(mockEng->seekHistory().empty(), "ZERO seeks sent to player while choosing segment!");

    // Wait briefly (< 0.55s settle) for async 10-second preview thumbnail for segment 4 and render scrub card!
    for (int i = 0; i < 20; ++i) {
        if (app.thumbnailService().getThumbnail(4).has_value()) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    app.tickFrame(0.016f);
    MB_REQUIRE(app.thumbnailService().getThumbnail(4).has_value(), "10-second preview thumbnail loaded for 00:40");
    MB_REQUIRE(mockEng->seekHistory().empty(), "Still zero seeks during brief preview window");
    app.renderSingleFrame();

    // Finish seeking (let ~0.60s settle elapse WITHOUT pressing Enter!) -> auto-commits ONE seek to 40000ms!
    for (int i = 0; i < 40; ++i) {
        app.tickFrame(0.016f);
    }
    MB_REQUIRE(!app.seekController().isScrubbing(), "Automatically exited scrubbing after finishing seek");
    MB_REQUIRE(
        mockEng->seekHistory().size() == 1 && mockEng->seekHistory()[0] == 40000,
        "Automatically committed exactly ONE seek to 00:40 without pressing Enter!"
    );

    // 4. Unified Playback Settings dialog (Up): Show Subtitles toggle + Subtitles submenu + Audio Streams submenu!
    app.dispatchCommand(UiCommand::Up);
    MB_REQUIRE(app.activeOverlay() == PlayerOverlay::Settings, "Up opened unified Playback Settings dialog");
    MB_REQUIRE(app.showSubtitles(), "Show Subtitles starts ON");
    app.renderSingleFrame();

    // Row 0: Toggle Show Subtitles OFF -> preserves active external subtitle -> toggle back ON!
    app.dispatchCommand(UiCommand::Confirm);
    MB_REQUIRE(!app.showSubtitles(), "Show Subtitles toggled OFF");
    MB_REQUIRE(app.activeExternalSubtitle().has_value(), "External subtitle preserved when toggled OFF");
    app.dispatchCommand(UiCommand::Confirm);
    MB_REQUIRE(app.showSubtitles(), "Show Subtitles toggled back ON");

    // Row 1: Open Subtitles submenu listing all subtitles -> select & return to Settings
    app.dispatchCommand(UiCommand::Down);
    app.dispatchCommand(UiCommand::Confirm);
    MB_REQUIRE(app.activeOverlay() == PlayerOverlay::Subtitles, "Opened Subtitles submenu from Settings");
    app.renderSingleFrame();
    app.dispatchCommand(UiCommand::Back);
    MB_REQUIRE(app.activeOverlay() == PlayerOverlay::Settings, "Back from Subtitles submenu returned to Settings");

    // Row 3: Open Audio Streams submenu -> pick Track 2 (Greek Stereo AAC) -> returns to Settings
    app.dispatchCommand(UiCommand::Down); // Row 2: Subtitle Encoding
    app.dispatchCommand(UiCommand::Down); // Row 3: Audio Streams
    app.dispatchCommand(UiCommand::Confirm);
    MB_REQUIRE(app.activeOverlay() == PlayerOverlay::Audio, "Opened Audio Streams submenu from Settings");
    app.renderSingleFrame();
    app.dispatchCommand(UiCommand::Down); // Track 2
    app.dispatchCommand(UiCommand::Confirm);
    MB_REQUIRE(app.activeOverlay() == PlayerOverlay::Settings, "Selecting Audio Stream returned to Settings");
    MB_REQUIRE(mockEng->currentAudioTrack() == 2, "Audio stream switched to Track 2");

    app.dispatchCommand(UiCommand::Back);
    MB_REQUIRE(app.activeOverlay() == PlayerOverlay::None, "Closed Playback Settings dialog");

    app.dispatchCommand(UiCommand::Back);
    MB_REQUIRE(app.currentScreen() == AppScreen::Browser, "Returned to KitFS Browser");

    // 5. Add current SMB /Movies folder to KitFS Favourites & test Copy Path!
    MB_REQUIRE(app.browserController()->openPath("smb://192.168.1.50/Movies"), "Open SMB /Movies");
    app.browserController()->activateAction(kitfs::ui::ActionKind::CopyPath);
    MB_REQUIRE(
        app.browserController()->lastCopiedPath() == "smb://192.168.1.50/Movies/Matrix.mkv",
        "Copy Path copied focused SMB file URI in MovieBlast"
    );
    app.browserController()->focusFileRow(0); // ".." -> current directory path
    app.browserController()->activateAction(kitfs::ui::ActionKind::CopyPath);
    MB_REQUIRE(
        app.browserController()->lastCopiedPath() == "smb://192.168.1.50/Movies",
        "Copy Path on '..' copied current SMB directory URI in MovieBlast"
    );
    app.browserController()->activateAction(kitfs::ui::ActionKind::Favourite);
    app.browserController()->openSourcesRoot();
    MB_REQUIRE(
        !app.browserController()->rows().empty() &&
            app.browserController()->rows()[0].kind == kitfs::ui::BrowserRow::Kind::FavouriteFolder &&
            app.browserController()->rows()[0].label == "Movies",
        "Favourited SMB Movies folder appears at top of Page 1 in MovieBlast"
    );

    app.shutdown();

    // 6. Restart MovieBlast with same dataDir: Favourite folder on Page 1 & saved SMB credentials auto-reconnect!
    {
        MovieBlastApp restarted;
        std::string err2;
        MB_REQUIRE(restarted.initialize(opts, &err2), "Re-init MovieBlastApp: " + err2);
        restarted.fileSystem().registerBackend("smb", mockSmb);
        restarted.browserController()->openSourcesRoot();
        MB_REQUIRE(
            !restarted.browserController()->rows().empty() &&
                restarted.browserController()->rows()[0].kind == kitfs::ui::BrowserRow::Kind::FavouriteFolder &&
                restarted.browserController()->rows()[0].label == "Movies",
            "Favourite SMB folder persisted on Page 1 across MovieBlast restart"
        );
        MB_REQUIRE(
            restarted.fileSystem().credentials().hasSavedCredentialsForUri(
                kitfs::Uri::parse("smb://192.168.1.50/Movies").value()
            ),
            "Saved SMB credentials persisted across MovieBlast restart"
        );
        restarted.browserController()->activateFileRow(0);
        MB_REQUIRE(
            restarted.browserController()->focusPane() == kitfs::ui::FocusPane::FileList &&
                restarted.browserController()->currentDirectory().toString(false) == "smb://192.168.1.50/Movies",
            "Clicking Favourite folder on Page 1 auto-reconnected with zero password prompt!"
        );
        restarted.shutdown();
    }

    std::filesystem::remove_all(dataDir);
}

void testLanAutoListServersAndSaveCredentialsAutoReconnect() {
    const auto dataDir = std::filesystem::temp_directory_path() / "movieblast_lan_discovery_test";
    std::filesystem::remove_all(dataDir);

    class FakeLanProvider final : public kitfs::DiscoveryProvider {
    public:
        std::string name() const override { return "Bonjour"; }
        std::vector<kitfs::DiscoveredServer> discover(
            const std::vector<kitfs::Protocol>&,
            std::chrono::milliseconds,
            const std::atomic<bool>&
        ) override {
            return {
                kitfs::DiscoveredServer {
                    "disc_livingroom_nas", "LivingRoom NAS", kitfs::Protocol::Smb,
                    "192.168.1.88", "livingroom.local", 445, "/", "Bonjour"
                }
            };
        }
    };

    auto mockSmb = std::make_shared<MockSmbMovieBackend>();

    // Session 1: auto-discovered LAN server appears with NO IP/port typing -> sign in & save credentials!
    {
        LaunchOptions opts;
        opts.dataDirOverride = dataDir;
        opts.hidden = true;
        opts.useMockEngine = true;

        MovieBlastApp app;
        std::string err;
        MB_REQUIRE(app.initialize(opts, &err), "Init MovieBlastApp: " + err);
        app.fileSystem().registerBackend("smb", mockSmb);
        app.fileSystem().discovery().stop();
        app.fileSystem().discovery().setProvider(std::make_shared<FakeLanProvider>());
        app.browserController()->triggerNetworkScan();

        for (int i = 0; i < 60 && app.fileSystem().discovery().isScanning(); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        app.tickFrame(0.016f);

        int discIdx = -1;
        for (int i = 0; i < static_cast<int>(app.browserController()->rows().size()); ++i) {
            const auto& r = app.browserController()->rows()[static_cast<std::size_t>(i)];
            if (r.kind == kitfs::ui::BrowserRow::Kind::DiscoveredServer && r.label == "LivingRoom NAS") {
                discIdx = i;
                break;
            }
        }
        MB_REQUIRE(discIdx >= 0, "LivingRoom NAS auto-listed in MovieBlast browser");

        app.browserController()->activateFileRow(discIdx);
        MB_REQUIRE(
            app.browserController()->focusPane() == kitfs::ui::FocusPane::CredentialsModal,
            "Credentials modal opened for discovered SMB server"
        );
        MB_REQUIRE(
            app.browserController()->credentialsDialog()->showSaveCredentials &&
                app.browserController()->credentialsDialog()->saveCredentials,
            "Save Credentials enabled and checked by default"
        );
        app.renderSingleFrame();

        // Enter tv / pass, skip domain, keep Save Credentials ON, submit Connect!
        for (char c : std::string("tv")) app.dispatchTextChar(c);
        app.dispatchCommand(UiCommand::Down); // Password
        for (char c : std::string("pass")) app.dispatchTextChar(c);
        app.dispatchCommand(UiCommand::Down); // Domain
        app.dispatchCommand(UiCommand::Down); // Save Credentials (keep ON)
        app.dispatchCommand(UiCommand::Down); // Connect
        app.dispatchCommand(UiCommand::Confirm);

        MB_REQUIRE(
            app.browserController()->focusPane() == kitfs::ui::FocusPane::FileList &&
                !app.browserController()->isAtSourcesRoot(),
            "Connected to discovered LivingRoom NAS and listed shares"
        );
        app.shutdown();
    }

    // Session 2: fresh MovieBlast restarts -> auto-lists LivingRoom NAS with [SAVED] and connects directly!
    {
        LaunchOptions opts;
        opts.dataDirOverride = dataDir;
        opts.hidden = true;
        opts.useMockEngine = true;

        MovieBlastApp app2;
        std::string err;
        MB_REQUIRE(app2.initialize(opts, &err), "Restart MovieBlastApp: " + err);
        app2.fileSystem().registerBackend("smb", mockSmb);
        app2.fileSystem().discovery().stop();
        app2.fileSystem().discovery().setProvider(std::make_shared<FakeLanProvider>());
        app2.browserController()->triggerNetworkScan();

        for (int i = 0; i < 60 && app2.fileSystem().discovery().isScanning(); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        app2.tickFrame(0.016f);

        int discIdx = -1;
        for (int i = 0; i < static_cast<int>(app2.browserController()->rows().size()); ++i) {
            const auto& r = app2.browserController()->rows()[static_cast<std::size_t>(i)];
            if (r.kind == kitfs::ui::BrowserRow::Kind::DiscoveredServer && r.label == "LivingRoom NAS") {
                discIdx = i;
                break;
            }
        }
        MB_REQUIRE(discIdx >= 0, "LivingRoom NAS auto-listed on restart");
        MB_REQUIRE(
            app2.browserController()->rows()[static_cast<std::size_t>(discIdx)].hasSavedCredentials,
            "LivingRoom NAS shows saved credentials badge"
        );

        app2.browserController()->activateFileRow(discIdx);
        MB_REQUIRE(
            app2.browserController()->focusPane() == kitfs::ui::FocusPane::FileList &&
                app2.browserController()->currentDirectory().toString(false) == "smb://192.168.1.88/",
            "Auto-reconnected to discovered LAN server with zero login prompt!"
        );
        app2.shutdown();
    }

    std::filesystem::remove_all(dataDir);
}

void testPerMovieAudioAndSubtitlePrefsAndExternalVsInternalRules() {
    const auto dataDir = std::filesystem::temp_directory_path() / "movieblast_per_movie_prefs_test";
    std::filesystem::remove_all(dataDir);

    auto mockSmb = std::make_shared<MockSmbMovieBackend>();

    // Session 1: verify external-always-on, internal-manual-only, and per-file isolation (never global!)
    {
        LaunchOptions opts;
        opts.dataDirOverride = dataDir;
        opts.hidden = true;
        opts.useMockEngine = true;

        MovieBlastApp app;
        std::string err;
        MB_REQUIRE(app.initialize(opts, &err), "Init MovieBlastApp: " + err);
        app.fileSystem().registerBackend("smb", mockSmb);
        app.fileSystem().credentials().setForUri(
            kitfs::Uri::parse("smb://192.168.1.50/Movies").value(),
            kitfs::Credentials { "tv", "pass", "", false },
            true
        );

        auto* mockEng = dynamic_cast<MockMediaEngine*>(app.mediaEngine());
        MB_REQUIRE(mockEng != nullptr, "MockMediaEngine active");

        // 1. Open Matrix.mkv (HAS external Matrix.el.srt) -> ALWAYS enabled & loaded!
        auto matrixRes = app.fileSystem().resolve("smb://192.168.1.50/Movies/Matrix.mkv").value();
        MB_REQUIRE(app.openVideoResource(matrixRes), "Open Matrix.mkv");
        MB_REQUIRE(app.showSubtitles(), "External subtitle ALWAYS enabled on first open");
        MB_REQUIRE(app.activeExternalSubtitle().has_value(), "External Matrix.el.srt loaded");
        MB_REQUIRE(mockEng->currentEmbeddedSubtitleTrack() == -1, "Internal SPU disabled when external sub active");
        MB_REQUIRE(mockEng->currentAudioTrack() == 1, "Default audio track 1");

        // Disable subtitles & switch audio to Track 2 ONLY on Matrix.mkv!
        app.setShowSubtitles(false);
        MB_REQUIRE(!app.showSubtitles(), "Disabled subtitles on Matrix.mkv");
        app.dispatchCommand(UiCommand::Up);    // Playback Settings
        app.dispatchCommand(UiCommand::Down);  // Subtitles
        app.dispatchCommand(UiCommand::Down);  // Encoding
        app.dispatchCommand(UiCommand::Down);  // Audio Streams
        app.dispatchCommand(UiCommand::Confirm);
        app.dispatchCommand(UiCommand::Down);  // Track 2
        app.dispatchCommand(UiCommand::Confirm);
        app.dispatchCommand(UiCommand::Back);
        MB_REQUIRE(mockEng->currentAudioTrack() == 2, "Switched Matrix.mkv audio to Track 2");

        // 2. Open OtherWithExt.mkv (HAS external OtherWithExt.srt) -> Matrix.mkv's choices MUST NOT bleed over!
        auto otherRes = app.fileSystem().resolve("smb://192.168.1.50/Movies/OtherWithExt.mkv").value();
        MB_REQUIRE(app.openVideoResource(otherRes), "Open OtherWithExt.mkv");
        MB_REQUIRE(app.showSubtitles(), "Disabling subs on Matrix.mkv did NOT disable subs globally!");
        MB_REQUIRE(
            app.activeExternalSubtitle().has_value() &&
                app.activeExternalSubtitle()->label == "OtherWithExt.srt",
            "OtherWithExt.srt auto-loaded & enabled"
        );
        MB_REQUIRE(mockEng->currentAudioTrack() == 1, "Audio choice on Matrix.mkv did NOT leak globally!");

        // 3. Open InternalOnly.mkv (NO external sidecar!) -> internal subtitle MUST start DISABLED!
        auto internalRes = app.fileSystem().resolve("smb://192.168.1.50/Movies/InternalOnly.mkv").value();
        MB_REQUIRE(app.openVideoResource(internalRes), "Open InternalOnly.mkv");
        app.tickFrame(0.016f);
        MB_REQUIRE(!app.showSubtitles(), "Internal-only movie starts with subtitles OFF");
        MB_REQUIRE(!app.activeExternalSubtitle().has_value(), "No external subtitle for InternalOnly.mkv");
        MB_REQUIRE(
            mockEng->currentEmbeddedSubtitleTrack() == -1,
            "Internal/embedded subtitle stream suppressed until manually enabled by user"
        );

        // Manually enable embedded subtitle Track 1 via Playback Settings -> Subtitles submenu!
        // In /Movies, rows are: [0] Matrix.el.srt, [1] OtherWithExt.srt, [2] [EMBEDDED] Track 1
        app.dispatchCommand(UiCommand::Up);   // Playback Settings
        app.dispatchCommand(UiCommand::Down); // Row 1: Subtitles submenu
        app.dispatchCommand(UiCommand::Confirm);
        MB_REQUIRE(app.activeOverlay() == PlayerOverlay::Subtitles, "Opened Subtitles submenu");
        app.dispatchCommand(UiCommand::Down); // Row 1: OtherWithExt.srt
        app.dispatchCommand(UiCommand::Down); // Row 2: [EMBEDDED] Embedded Track 1 (English)
        app.dispatchCommand(UiCommand::Confirm);
        MB_REQUIRE(app.showSubtitles(), "Manually selecting embedded track enabled subtitles");
        MB_REQUIRE(mockEng->currentEmbeddedSubtitleTrack() == 1, "Embedded subtitle track 1 activated");
        app.dispatchCommand(UiCommand::Back);

        app.shutdown();
    }

    // Session 2: Restart MovieBlast -> verify ALL per-movie settings remembered independently!
    {
        LaunchOptions opts;
        opts.dataDirOverride = dataDir;
        opts.hidden = true;
        opts.useMockEngine = true;

        MovieBlastApp app2;
        std::string err;
        MB_REQUIRE(app2.initialize(opts, &err), "Restart MovieBlastApp: " + err);
        app2.fileSystem().registerBackend("smb", mockSmb);
        auto* mockEng2 = dynamic_cast<MockMediaEngine*>(app2.mediaEngine());
        MB_REQUIRE(mockEng2 != nullptr, "MockMediaEngine active on restart");

        // Matrix.mkv remembers: subtitles OFF + Audio Track 2
        auto matrixRes = app2.fileSystem().resolve("smb://192.168.1.50/Movies/Matrix.mkv").value();
        MB_REQUIRE(app2.openVideoResource(matrixRes), "Re-open Matrix.mkv after restart");
        app2.tickFrame(0.016f);
        MB_REQUIRE(!app2.showSubtitles(), "Matrix.mkv remembered Show Subtitles = OFF");
        MB_REQUIRE(mockEng2->currentAudioTrack() == 2, "Matrix.mkv remembered Audio Track 2");
        MB_REQUIRE(mockEng2->currentEmbeddedSubtitleTrack() == -1, "Matrix.mkv keeps internal SPU OFF");

        // InternalOnly.mkv remembers: manually-enabled Embedded Track 1 + Audio Track 1
        auto internalRes = app2.fileSystem().resolve("smb://192.168.1.50/Movies/InternalOnly.mkv").value();
        MB_REQUIRE(app2.openVideoResource(internalRes), "Re-open InternalOnly.mkv after restart");
        app2.tickFrame(0.016f);
        MB_REQUIRE(app2.showSubtitles(), "InternalOnly.mkv remembered Show Subtitles = ON");
        MB_REQUIRE(mockEng2->currentEmbeddedSubtitleTrack() == 1, "InternalOnly.mkv remembered Embedded Track 1");
        MB_REQUIRE(mockEng2->currentAudioTrack() == 1, "InternalOnly.mkv kept default Audio Track 1");

        // OtherWithExt.mkv still opens with external sub ON + Audio Track 1
        auto otherRes = app2.fileSystem().resolve("smb://192.168.1.50/Movies/OtherWithExt.mkv").value();
        MB_REQUIRE(app2.openVideoResource(otherRes), "Re-open OtherWithExt.mkv after restart");
        app2.tickFrame(0.016f);
        MB_REQUIRE(app2.showSubtitles(), "OtherWithExt.mkv still enables external subtitle");
        MB_REQUIRE(
            app2.activeExternalSubtitle().has_value() &&
                app2.activeExternalSubtitle()->label == "OtherWithExt.srt",
            "OtherWithExt.srt still active"
        );
        MB_REQUIRE(mockEng2->currentAudioTrack() == 1, "OtherWithExt.mkv still uses Audio Track 1");

        app2.shutdown();
    }

    std::filesystem::remove_all(dataDir);
}

void testCyrillicCp1251FilenameEncodingAndPersistence() {
    const auto dataDir = std::filesystem::temp_directory_path() / "movieblast_cp1251_encoding_test";
    std::filesystem::remove_all(dataDir);

    // Mock legacy FTP server returning raw CP1251 Cyrillic bytes for "Матрица.mkv" and "Матрица.srt"
    class LegacyCp1251FtpBackend final : public kitfs::VfsBackend {
    public:
        LegacyCp1251FtpBackend() {
            // "Матрица" in CP1251: CC E0 F2 F0 E8 F6 E0
            rawMovieName_ = "\xCC\xE0\xF2\xF0\xE8\xF6\xE0.mkv";
            rawSubName_ = "\xCC\xE0\xF2\xF0\xE8\xF6\xE0.srt";
            const std::string sub =
                "1\r\n00:00:01,000 --> 00:00:10,000\r\n"
                "\xCF\xF0\xE8\xE2\xE5\xF2 \xEC\xE8\xF0!\r\n"; // "Привет мир!" in CP1251
            subBytes_.assign(sub.begin(), sub.end());
        }

        std::string name() const override { return "ftp"; }
        kitfs::BackendCapabilities capabilities() const noexcept override { return {}; }
        bool buffersWritesUntilClose() const noexcept override { return false; }

        kitfs::Result<void> connect(const kitfs::Uri&, const std::optional<kitfs::Credentials>&) override {
            return kitfs::Result<void>::success();
        }
        void disconnect(const std::string&) override {}
        bool isConnected(const std::string&) const override { return true; }

        kitfs::Result<std::vector<kitfs::Entry>> list(
            const kitfs::Uri& directory,
            const std::optional<kitfs::Credentials>&
        ) override {
            std::vector<kitfs::Entry> out;
            if (directory.path() == "/" || directory.path() == "/Films") {
                kitfs::Entry movie;
                movie.name = rawMovieName_;
                movie.uri = directory.withoutCredentials().child(rawMovieName_).toString(false);
                movie.type = kitfs::EntryType::File;
                movie.size = 1024;
                out.push_back(std::move(movie));

                kitfs::Entry sub;
                sub.name = rawSubName_;
                sub.uri = directory.withoutCredentials().child(rawSubName_).toString(false);
                sub.type = kitfs::EntryType::File;
                sub.size = subBytes_.size();
                out.push_back(std::move(sub));
            }
            return out;
        }

        kitfs::Result<kitfs::Entry> stat(
            const kitfs::Uri& target,
            const std::optional<kitfs::Credentials>&
        ) override {
            kitfs::Entry e;
            e.name = target.filename();
            e.uri = target.withoutCredentials().toString(false);
            e.type = kitfs::EntryType::File;
            e.size = (target.filename() == rawSubName_) ? subBytes_.size() : 1024;
            return e;
        }

        kitfs::Result<std::unique_ptr<kitfs::InputStream>> openRead(
            const kitfs::Uri& target,
            const std::optional<kitfs::Credentials>&
        ) override {
            if (target.filename() == rawSubName_) {
                return std::unique_ptr<kitfs::InputStream>(new kitfs::MemoryInputStream(subBytes_));
            }
            if (target.filename() == rawMovieName_) {
                return std::unique_ptr<kitfs::InputStream>(
                    new kitfs::MemoryInputStream(std::vector<std::uint8_t> { 'M', 'K', 'V' })
                );
            }
            return kitfs::Error::make(kitfs::ErrorCode::NotFound, "Not found");
        }

        kitfs::Result<std::unique_ptr<kitfs::OutputStream>> openWrite(
            const kitfs::Uri&, kitfs::WriteMode, const std::optional<kitfs::Credentials>&
        ) override {
            return kitfs::Error::make(kitfs::ErrorCode::UnsupportedOperation, "Read-only");
        }
        kitfs::Result<void> mkdir(const kitfs::Uri&, const std::optional<kitfs::Credentials>&) override {
            return kitfs::Result<void>::success();
        }
        kitfs::Result<void> remove(const kitfs::Uri&, bool, const std::optional<kitfs::Credentials>&) override {
            return kitfs::Result<void>::success();
        }
        kitfs::Result<void> rename(
            const kitfs::Uri&, const kitfs::Uri&, const std::optional<kitfs::Credentials>&
        ) override {
            return kitfs::Result<void>::success();
        }

    private:
        std::string rawMovieName_;
        std::string rawSubName_;
        std::vector<std::uint8_t> subBytes_;
    };

    auto legacyFtp = std::make_shared<LegacyCp1251FtpBackend>();

    // Session 1: Set CP1251 via MovieBlastApp -> KitFS decodes "Матрица.mkv", opens it & matches "Матрица.srt"!
    {
        LaunchOptions opts;
        opts.dataDirOverride = dataDir;
        opts.hidden = true;
        opts.useMockEngine = true;

        MovieBlastApp app;
        std::string err;
        MB_REQUIRE(app.initialize(opts, &err), "Init MovieBlastApp: " + err);
        app.fileSystem().registerBackend("ftp", legacyFtp);

        app.setFilenameEncoding(kitfs::TextEncoding::Cp1251);
        MB_REQUIRE(
            app.fileSystem().fallbackFilenameEncoding() == kitfs::TextEncoding::Cp1251,
            "KitFS fallback filename encoding updated to CP1251"
        );
        MB_REQUIRE(app.browserController()->openPath("ftp://legacy.lan/Films"), "Open legacy FTP folder");
        app.renderSingleFrame();

        int movieIdx = -1;
        for (int i = 0; i < static_cast<int>(app.browserController()->rows().size()); ++i) {
            if (app.browserController()->rows()[static_cast<std::size_t>(i)].label == "Матрица.mkv") {
                movieIdx = i;
                break;
            }
        }
        MB_REQUIRE(movieIdx >= 0, "CP1251 filename decoded cleanly as UTF-8 'Матрица.mkv'");

        // Activate Cyrillic movie -> raw wire URI opens cleanly AND matches sidecar "Матрица.srt"!
        app.browserController()->activateFileRow(movieIdx);
        MB_REQUIRE(app.currentScreen() == AppScreen::Player, "Opened CP1251 Cyrillic movie cleanly");
        MB_REQUIRE(app.showSubtitles() && app.activeExternalSubtitle().has_value(), "Matched Cyrillic sidecar Матрица.srt");
        MB_REQUIRE(app.activeExternalSubtitle()->label == "Матрица.srt", "Sidecar label decoded to UTF-8");
        app.renderSingleFrame();
        app.shutdown();
    }

    // Session 2: Restart MovieBlast -> default CP1251 encoding persisted and passed into KitFS at init!
    {
        LaunchOptions opts;
        opts.dataDirOverride = dataDir;
        opts.hidden = true;
        opts.useMockEngine = true;

        MovieBlastApp app2;
        std::string err;
        MB_REQUIRE(app2.initialize(opts, &err), "Restart MovieBlastApp: " + err);
        MB_REQUIRE(app2.filenameEncoding() == kitfs::TextEncoding::Cp1251, "MovieBlast persisted CP1251 encoding");
        MB_REQUIRE(
            app2.fileSystem().fallbackFilenameEncoding() == kitfs::TextEncoding::Cp1251,
            "KitFS initialized with persisted CP1251 fallback encoding"
        );
        app2.shutdown();
    }

    std::filesystem::remove_all(dataDir);
}

void runAll() {
    testEndToEndSmbRegisterBrowseNetflixSeekAndGreekSubtitles();
    testLanAutoListServersAndSaveCredentialsAutoReconnect();
    testPerMovieAudioAndSubtitlePrefsAndExternalVsInternalRules();
    testCyrillicCp1251FilenameEncodingAndPersistence();
}

} // namespace

int main() {
    return movieblast::test::runTestSuite("AppIntegrationTests", &runAll);
}
