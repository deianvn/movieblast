#include "TestHarness.hpp"
#include "SlowMediaBackend.hpp"
#include "media/AsyncMediaEngine.hpp"

#include "media/MockMediaEngine.hpp"
#include "subtitles/SubtitleRenderer.hpp"
#include "ui/MovieBlastApp.hpp"

#include <kitfs/kitfs.hpp>
#include <kit2d/testing/Runtime.hpp>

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

    // 3. Lightweight 10-second seeking without preview, waiting for explicit OK click:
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

    // Wait > 0.60s WITHOUT pressing OK -> stays scrubbing with zero preview work and zero auto-commit!
    for (int i = 0; i < 40; ++i) {
        app.tickFrame(0.016f);
    }
    MB_REQUIRE(app.seekController().isScrubbing(), "Stays scrubbing until OK is clicked");
    MB_REQUIRE(mockEng->seekHistory().empty(), "Does NOT auto-commit before OK is clicked");
    MB_REQUIRE(!app.thumbnailService().getThumbnail(4).has_value(), "No preview thumbnail work during seek");
    app.renderSingleFrame();

    // Press OK/Confirm -> commits ONE seek to 40000ms and starts playing!
    app.dispatchCommand(UiCommand::Confirm);
    MB_REQUIRE(!app.seekController().isScrubbing(), "Exited scrubbing on OK click");
    MB_REQUIRE(
        mockEng->seekHistory().size() == 1 && mockEng->seekHistory()[0] == 40000,
        "Committed exactly ONE seek to 00:40 on OK click"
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
    // This test explicitly opts into KitFS file-manager actions; MovieBlast's
    // normal video browser intentionally exposes only its two custom actions.
    app.browserController()->setActions(kitfs::ui::Actions::COPY_PATH | kitfs::ui::Actions::FAVOURITES);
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

        // Enter tv / pass, keep Save Credentials ON, submit Connect!
        app.dispatchCommand(UiCommand::Confirm);
        MB_REQUIRE(app.browserController()->credentialsDialog()->oskOpen, "Remote OK opens username keyboard");
        app.dispatchCommand(UiCommand::Confirm);
        MB_REQUIRE(app.browserController()->credentialsDialog()->username == "q", "Remote OK enters a keyboard character");
        app.dispatchCommand(UiCommand::Back);
        MB_REQUIRE(!app.browserController()->credentialsDialog()->oskOpen,
                   "Back dismisses the keyboard while retaining the login dialog");
        app.dispatchBackspace();
        for (char c : std::string("tv")) app.dispatchTextChar(c);
        app.dispatchCommand(UiCommand::Down); // Password
        app.dispatchCommand(UiCommand::Confirm);
        MB_REQUIRE(app.browserController()->credentialsDialog()->oskOpen, "Remote OK opens password keyboard");
        app.dispatchCommand(UiCommand::Confirm);
        MB_REQUIRE(app.browserController()->credentialsDialog()->password == "q", "Password field accepts remote keyboard input");
        app.dispatchCommand(UiCommand::Back);
        app.dispatchBackspace();
        for (char c : std::string("pass")) app.dispatchTextChar(c);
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

void testPhoneMobileBrowserAndLeftRightTapSeekControls() {
    const auto root = std::filesystem::temp_directory_path() / "movieblast_phone_mode_test";
    std::filesystem::remove_all(root);
    const auto dataDir = root / "data";
    const auto moviesDir = root / "movies";
    std::filesystem::create_directories(moviesDir);

    {
        kitfs::FileSystem seed;
        MB_REQUIRE(seed.localResource(moviesDir / "Action.mkv").writeText("MKV").ok(), "Write Action.mkv");
        for (int i = 0; i < 24; ++i)
            MB_REQUIRE(seed.localResource(moviesDir / ("Movie_" + std::to_string(i) + ".mkv")).writeText("MKV").ok(),
                       "Write scroll fixture");
        MB_REQUIRE(
            seed.localResource(moviesDir / "Action.srt")
                .writeText("1\r\n00:00:05,000 --> 00:00:50,000\r\nHello Mobile!\r\n").ok(),
            "Write Action.srt"
        );
    }

    LaunchOptions opts;
    opts.dataDirOverride = dataDir;
    opts.layoutOverride = movieblast::core::LayoutPreference::Phone;
    opts.hidden = true;
    opts.useMockEngine = true;

    MovieBlastApp app;
    std::string err;
    MB_REQUIRE(app.initialize(opts, &err), "Init MovieBlastApp in Phone mode: " + err);
    MB_REQUIRE(app.isPhoneLayout(), "MovieBlast Phone mode activates KitFS mobile layout");
    MB_REQUIRE(
        app.browserView() != nullptr && app.browserView()->layoutMode() == kitfs::ui::LayoutMode::Phone,
        "KitFS BrowserView configured explicitly to LayoutMode::Phone"
    );
    MB_REQUIRE(app.browserController()->openPath(moviesDir.string()), "Open movies folder");
    app.renderSingleFrame();

    // Verify long-press on Phone mobile browser opens KitFS Context Actions sheet!
    // Phone bounds: 480x860 -> listInnerY=132, rowH=56; slot 0="..", slot 1="Action.mkv"
    const float movieRowY = 132.0f + 1.5f * 56.0f;
    app.dispatchTouch(TouchEventPhase::Down, 220.0f, movieRowY);
    app.tickFrame(0.50f);
    MB_REQUIRE(
        app.browserController()->focusPane() == kitfs::ui::FocusPane::ContextMenu,
        "Hold finger on mobile browser opens KitFS Context Actions sheet"
    );
    app.dispatchTouch(TouchEventPhase::Up, 220.0f, movieRowY);
    // Tap dimmed backdrop to dismiss sheet
    app.dispatchTouch(TouchEventPhase::Down, 220.0f, 30.0f);
    app.dispatchTouch(TouchEventPhase::Up, 220.0f, 30.0f);
    MB_REQUIRE(app.browserController()->focusPane() == kitfs::ui::FocusPane::FileList, "Dismissed mobile sheet");

    app.dispatchTouch(TouchEventPhase::Down, 220.0f, 520.0f);
    app.tickFrame(0.016f);
    app.dispatchTouch(TouchEventPhase::Move, 220.0f, 480.0f);
    app.dispatchTouch(TouchEventPhase::Up, 220.0f, 480.0f);
    const int releasedOffset = app.browserController()->scrollOffset();
    app.tickFrame(0.1f);
    MB_REQUIRE(app.browserController()->scrollOffset() > releasedOffset, "Phone flick coasts in MovieBlast's browser");
    app.dispatchTouch(TouchEventPhase::Down, 220.0f, 400.0f);
    const int stoppedOffset = app.browserController()->scrollOffset();
    app.dispatchTouch(TouchEventPhase::Up, 220.0f, 400.0f);
    app.tickFrame(0.1f);
    MB_REQUIRE(app.browserController()->scrollOffset() == stoppedOffset, "Touch stopped MovieBlast browser momentum");
    MB_REQUIRE(app.currentScreen() == AppScreen::Browser, "Stopping momentum did not play a movie");
    app.browserController()->scrollByRows(-app.browserController()->scrollOffset());
    app.renderSingleFrame();

    // Tap Action.mkv in KitFS mobile browser -> launches video player!
    app.dispatchTouch(TouchEventPhase::Down, 220.0f, movieRowY);
    app.tickFrame(0.04f);
    app.dispatchTouch(TouchEventPhase::Up, 220.0f, movieRowY);
    MB_REQUIRE(app.currentScreen() == AppScreen::Player, "Tapping movie opened Player");
    app.renderSingleFrame();

    auto* mockEng = dynamic_cast<MockMediaEngine*>(app.mediaEngine());
    MB_REQUIRE(mockEng != nullptr, "MockMediaEngine active");
    MB_REQUIRE(mockEng->state() == PlaybackState::Playing, "Playback started");

    // 1. Single tap on RIGHT SIDE -> does NOT seek; pauses playback after double-tap window!
    app.dispatchTouch(TouchEventPhase::Down, 410.0f, 430.0f);
    app.tickFrame(0.04f);
    app.dispatchTouch(TouchEventPhase::Up, 410.0f, 430.0f);
    MB_REQUIRE(!app.seekController().isScrubbing(), "Single right-side tap must NOT seek");
    for (int i = 0; i < 8; ++i) app.tickFrame(0.04f); // 0.32s > 0.28s window
    MB_REQUIRE(!app.seekController().isScrubbing(), "Single right-side tap still did not seek");
    MB_REQUIRE(mockEng->state() == PlaybackState::Paused, "Single right-side tap paused playback");

    // Single tap on LEFT SIDE -> resumes playback without seeking!
    app.dispatchTouch(TouchEventPhase::Down, 70.0f, 430.0f);
    app.tickFrame(0.04f);
    app.dispatchTouch(TouchEventPhase::Up, 70.0f, 430.0f);
    for (int i = 0; i < 8; ++i) app.tickFrame(0.04f);
    MB_REQUIRE(!app.seekController().isScrubbing(), "Single left-side tap must NOT seek");
    MB_REQUIRE(mockEng->state() == PlaybackState::Playing, "Single left-side tap resumed playback");

    // 2. Double-tap RIGHT SIDE (x = 410 / 480 > 65%) + 2 follow-up taps -> +30s without premature seeks!
    for (int i = 0; i < 4; ++i) {
        app.dispatchTouch(TouchEventPhase::Down, 410.0f, 430.0f);
        app.tickFrame(0.04f);
        app.dispatchTouch(TouchEventPhase::Up, 410.0f, 430.0f);
        app.tickFrame(0.04f);
    }
    MB_REQUIRE(app.seekController().isScrubbing(), "Double-tap right side entered scrub preview");
    MB_REQUIRE(app.seekController().targetTimeMs() == 30000, "Double-tap + 2 follow-up taps selected +30s (00:30)");
    MB_REQUIRE(mockEng->seekHistory().empty(), "No premature seek sent while rapidly tapping");
    app.renderSingleFrame();

    // Wait > 0.60s without tapping center -> does NOT auto-commit!
    for (int i = 0; i < 16; ++i) {
        app.tickFrame(0.04f);
    }
    MB_REQUIRE(app.seekController().isScrubbing(), "Stays scrubbing until center tap / OK");
    MB_REQUIRE(mockEng->seekHistory().empty(), "No auto-commit before confirmation");

    // Tap CENTER to commit and play at 00:30!
    app.dispatchTouch(TouchEventPhase::Down, 240.0f, 430.0f);
    app.tickFrame(0.04f);
    app.dispatchTouch(TouchEventPhase::Up, 240.0f, 430.0f);
    MB_REQUIRE(!app.seekController().isScrubbing(), "Center tap committed right-side double-tap seek");
    MB_REQUIRE(mockEng->seekHistory().size() == 1 && mockEng->seekHistory().back() == 30000, "Committed seek to 30000ms");

    // 3. Double-tap LEFT SIDE (x = 70 / 480 < 35%) + 1 follow-up tap -> -20s (00:30 -> 00:10)!
    for (int i = 0; i < 3; ++i) {
        app.dispatchTouch(TouchEventPhase::Down, 70.0f, 430.0f);
        app.tickFrame(0.04f);
        app.dispatchTouch(TouchEventPhase::Up, 70.0f, 430.0f);
        app.tickFrame(0.04f);
    }
    MB_REQUIRE(app.seekController().isScrubbing(), "Double-tap left side entered scrub preview");
    MB_REQUIRE(app.seekController().targetTimeMs() == 10000, "Double-tap + 1 tap left selected -20s (00:10)");
    app.renderSingleFrame();

    // Tap CENTER (x = 240 / 480) while scrubbing -> commits immediately!
    app.dispatchTouch(TouchEventPhase::Down, 240.0f, 430.0f);
    app.tickFrame(0.04f);
    app.dispatchTouch(TouchEventPhase::Up, 240.0f, 430.0f);
    MB_REQUIRE(!app.seekController().isScrubbing(), "Center tap committed scrub immediately");
    MB_REQUIRE(mockEng->seekHistory().size() == 2 && mockEng->seekHistory().back() == 10000, "Committed seek to 10000ms");

    // 4. Single tap CENTER while playing -> pauses playback immediately!
    app.dispatchTouch(TouchEventPhase::Down, 240.0f, 430.0f);
    app.tickFrame(0.04f);
    app.dispatchTouch(TouchEventPhase::Up, 240.0f, 430.0f);
    MB_REQUIRE(mockEng->state() == PlaybackState::Paused, "Center tap paused video immediately");

    // 4. Hold RIGHT SIDE (>= 0.28s) -> accelerates seek; lifting finger releases with zero overshoot!
    app.dispatchTouch(TouchEventPhase::Down, 420.0f, 430.0f);
    for (int i = 0; i < 20; ++i) app.tickFrame(0.04f); // 0.80s hold
    MB_REQUIRE(app.seekRepeatGate().isAnyHeld() && app.seekController().targetTimeMs() > 10000, "Hold right side accelerated seek");
    const auto heldTarget = app.seekController().targetTimeMs();
    app.dispatchTouch(TouchEventPhase::Up, 420.0f, 430.0f);
    MB_REQUIRE(!app.seekRepeatGate().isAnyHeld(), "Releasing finger stopped hold-seek immediately");
    app.tickFrame(0.04f);
    MB_REQUIRE(app.seekController().targetTimeMs() == heldTarget, "Zero overshoot after finger release");

    // 5. Tap top-right MENU button (x = 415, y = 34) -> opens Playback Settings overlay!
    app.dispatchTouch(TouchEventPhase::Down, 415.0f, 34.0f);
    app.tickFrame(0.04f);
    app.dispatchTouch(TouchEventPhase::Up, 415.0f, 34.0f);
    MB_REQUIRE(app.activeOverlay() == PlayerOverlay::Settings, "Top-right MENU opened Settings overlay");
    app.renderSingleFrame();
    // Tap outside modal -> closes Settings overlay
    app.dispatchTouch(TouchEventPhase::Down, 240.0f, 40.0f);
    app.dispatchTouch(TouchEventPhase::Up, 240.0f, 40.0f);
    MB_REQUIRE(app.activeOverlay() == PlayerOverlay::None, "Tapping outside dismissed Settings overlay");

    // 6. Tap top-left < BACK button (x = 55, y = 34) -> exits Player cleanly back to KitFS Mobile Browser!
    // Cancel active scrub first if still pending
    if (app.seekController().isScrubbing()) {
        app.dispatchTouch(TouchEventPhase::Down, 55.0f, 34.0f);
        app.dispatchTouch(TouchEventPhase::Up, 55.0f, 34.0f);
    }
    app.dispatchTouch(TouchEventPhase::Down, 55.0f, 34.0f);
    app.dispatchTouch(TouchEventPhase::Up, 55.0f, 34.0f);
    MB_REQUIRE(app.currentScreen() == AppScreen::Browser, "Top-left < BACK returned to KitFS Mobile Browser");

    app.shutdown();
    std::filesystem::remove_all(root);
}

void testFileBlastHandoffCredentialTransferAndHttpStreamFallback() {
    const auto root = std::filesystem::temp_directory_path() / "movieblast_handoff_test";
    std::filesystem::remove_all(root);
    const auto dataDir = root / "data";
    const auto handoffFile = root / "handoff.dat";
    std::filesystem::create_directories(dataDir);

    // Authenticated mock SMB backend requiring user=cinema, pass=secret42
    class AuthSmbBackend final : public kitfs::VfsBackend {
    public:
        std::string name() const override { return "smb"; }
        kitfs::BackendCapabilities capabilities() const noexcept override {
            kitfs::BackendCapabilities c;
            c.requiresConnection = true;
            return c;
        }
        bool buffersWritesUntilClose() const noexcept override { return false; }

        kitfs::Result<void> connect(
            const kitfs::Uri& ep,
            const std::optional<kitfs::Credentials>& creds
        ) override {
            if (!creds || creds->username != "cinema" || creds->password != "secret42") {
                return kitfs::Error::make(kitfs::ErrorCode::AuthRequired, "SMB auth required");
            }
            connected_.insert(ep.endpointKey());
            return kitfs::Result<void>::success();
        }
        void disconnect(const std::string& key) override { connected_.erase(key); }
        bool isConnected(const std::string& key) const override { return connected_.count(key) > 0; }

        kitfs::Result<std::vector<kitfs::Entry>> list(
            const kitfs::Uri& dir,
            const std::optional<kitfs::Credentials>& creds
        ) override {
            if (!creds || creds->username != "cinema" || creds->password != "secret42") {
                return kitfs::Error::make(kitfs::ErrorCode::AuthRequired, "SMB auth required");
            }
            std::vector<kitfs::Entry> out;
            if (dir.path() == "/Movies") {
                kitfs::Entry mv;
                mv.name = "Inception.mkv";
                mv.uri = dir.withoutCredentials().child("Inception.mkv").toString(false);
                mv.type = kitfs::EntryType::File;
                mv.size = 4096;
                out.push_back(std::move(mv));

                kitfs::Entry sub;
                sub.name = "Inception.srt";
                sub.uri = dir.withoutCredentials().child("Inception.srt").toString(false);
                sub.type = kitfs::EntryType::File;
                sub.size = 64;
                out.push_back(std::move(sub));
            }
            return out;
        }
        kitfs::Result<kitfs::Entry> stat(
            const kitfs::Uri& target,
            const std::optional<kitfs::Credentials>& creds
        ) override {
            if (!creds || creds->username != "cinema" || creds->password != "secret42") {
                return kitfs::Error::make(kitfs::ErrorCode::AuthRequired, "SMB auth required");
            }
            kitfs::Entry e;
            e.name = target.filename();
            e.uri = target.withoutCredentials().toString(false);
            e.type = kitfs::EntryType::File;
            e.size = 4096;
            return e;
        }
        kitfs::Result<std::unique_ptr<kitfs::InputStream>> openRead(
            const kitfs::Uri& target,
            const std::optional<kitfs::Credentials>& creds
        ) override {
            if (!creds || creds->username != "cinema" || creds->password != "secret42") {
                return kitfs::Error::make(kitfs::ErrorCode::AuthRequired, "SMB auth required");
            }
            if (target.filename() == "Inception.srt") {
                const std::string srt = "1\r\n00:00:01,000 --> 00:00:12,000\r\nTransferred via FileBlast!\r\n";
                return std::unique_ptr<kitfs::InputStream>(
                    new kitfs::MemoryInputStream(std::vector<std::uint8_t>(srt.begin(), srt.end()))
                );
            }
            if (target.filename() == "Inception.mkv") {
                return std::unique_ptr<kitfs::InputStream>(
                    new kitfs::MemoryInputStream(std::vector<std::uint8_t> { 'M', 'K', 'V', 'H' })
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
        std::unordered_set<std::string> connected_;
    };

    // 1. Write 0600 handoff file, verify readHandoffFile parses & deletes it immediately
    movieblast::core::LaunchHandoffRequest req;
    req.mediaUri = "smb://192.168.1.90/Movies/Inception.mkv";
    req.fallbackStreamUrl = "http://127.0.0.1:49123/tok/Inception.mkv";
    req.displayTitle = "Inception.mkv";
    req.filenameEncoding = "cp1251";
    req.credUsername = "cinema";
    req.credPassword = "secret42";
    req.credDomain = "HOME";
    req.hasCredentials = true;
    req.saveCredentials = true;

    std::string ioErr;
    MB_REQUIRE(movieblast::core::writeHandoffFile(handoffFile, req, &ioErr), "Write handoff file: " + ioErr);
    MB_REQUIRE(std::filesystem::exists(handoffFile), "Handoff file exists before read");

    auto parsedReq = movieblast::core::readHandoffFile(handoffFile, /*deleteAfterRead=*/true, &ioErr);
    MB_REQUIRE(parsedReq.has_value(), "Read handoff file: " + ioErr);
    MB_REQUIRE(!std::filesystem::exists(handoffFile), "One-shot handoff file deleted immediately on read");
    MB_REQUIRE(parsedReq->credUsername == "cinema" && parsedReq->credPassword == "secret42", "Credentials preserved");
    MB_REQUIRE(parsedReq->filenameEncoding == "cp1251" && parsedReq->saveCredentials, "Encoding and save flag preserved");

    // 2. Apply handoff on fresh MovieBlastApp (zero prior SMB setup!) -> authenticates & plays natively + discovers sidecar!
    LaunchOptions opts;
    opts.dataDirOverride = dataDir;
    opts.hidden = true;
    opts.useMockEngine = true;

    MovieBlastApp app;
    std::string err;
    MB_REQUIRE(app.initialize(opts, &err), "Init MovieBlastApp: " + err);
    auto mockSmb = std::make_shared<AuthSmbBackend>();
    app.fileSystem().registerBackend("smb", mockSmb);

    MB_REQUIRE(app.applyLaunchHandoff(*parsedReq), "applyLaunchHandoff opened authenticated SMB movie");
    MB_REQUIRE(app.currentScreen() == AppScreen::Player, "Switched directly to Player");
    MB_REQUIRE(app.filenameEncoding() == kitfs::TextEncoding::Cp1251, "Applied transferred CP1251 encoding");
    MB_REQUIRE(app.activeExternalSubtitle().has_value(), "Discovered sidecar Inception.srt over transferred SMB creds");

    auto* mockEng = dynamic_cast<MockMediaEngine*>(app.mediaEngine());
    MB_REQUIRE(mockEng != nullptr, "MockMediaEngine active");
    MB_REQUIRE(
        mockEng->openedUri() == "smb://192.168.1.90/Movies/Inception.mkv",
        "Opened native SMB URI directly without falling back to loopback HTTP"
    );

    const auto parsedUri = kitfs::Uri::parse("smb://192.168.1.90/Movies/Inception.mkv");
    MB_REQUIRE(
        parsedUri.ok() && app.fileSystem().credentials().hasSavedCredentialsForUri(*parsedUri),
        "Saved transferred credentials persistently to MovieBlast vault when saveCredentials=true"
    );

    // 3. Fallback test: remote protocol unavailable/fails -> seamlessly falls back to FileBlast HTTP stream URL!
    movieblast::core::LaunchHandoffRequest fallbackReq;
    fallbackReq.mediaUri = "webdav://offline.local/dav/Clip.mkv";
    fallbackReq.fallbackStreamUrl = "http://127.0.0.1:49123/abc/Clip.mkv";
    fallbackReq.displayTitle = "Clip.mkv";
    MB_REQUIRE(app.applyLaunchHandoff(fallbackReq), "applyLaunchHandoff succeeded via fallback HTTP stream URL");
    MB_REQUIRE(app.currentScreen() == AppScreen::Player, "Player active for fallback HTTP stream");
    MB_REQUIRE(
        mockEng->openedUri() == "http://127.0.0.1:49123/abc/Clip.mkv",
        "Fallback opened direct HTTP stream URL in media engine"
    );
    MB_REQUIRE(
        app.activeMediaKey() == "webdav://offline.local/dav/Clip.mkv",
        "Preserved canonical remote URI as resume/prefs key"
    );
    app.renderSingleFrame();

    app.shutdown();
    std::filesystem::remove_all(root);
}

void testPlaybackModeSwitchPreservesPositionAndPause() {
    const auto root = std::filesystem::temp_directory_path() / "movieblast_playback_mode_test";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    LaunchOptions options;
    options.dataDirOverride = root;
    options.hidden = true;
    options.useMockEngine = true;
    MovieBlastApp app;
    std::string err;
    MB_REQUIRE(app.initialize(options, &err), "Initialize playback mode test: " + err);
    auto first = app.fileSystem().localResource(root / "first.mkv");
    auto second = app.fileSystem().localResource(root / "second.mkv");
    MB_REQUIRE(first.writeText("FAKE_VIDEO").ok() && second.writeText("FAKE_VIDEO").ok(), "Create test media");
    MB_REQUIRE(app.openVideoResource(first), "Open first movie");
    auto* engine = dynamic_cast<MockMediaEngine*>(app.mediaEngine());
    MB_REQUIRE(engine != nullptr, "Mock media engine available");
    engine->advanceSimulatedMs(45000);
    engine->setVolume(42);
    engine->pause();
    app.setPlaybackMode(movieblast::core::PlaybackMode::Ffmpeg);
    MB_REQUIRE(app.playbackMode() == movieblast::core::PlaybackMode::Ffmpeg, "Mode changed");
    MB_REQUIRE(engine->currentTimeMs() == 45000, "Switch resumes at the same timestamp");
    MB_REQUIRE(engine->state() == PlaybackState::Paused && engine->volume() == 42,
               "Switch preserves pause and volume");
    app.dispatchCommand(UiCommand::Up);
    for (int i = 0; i < 5; ++i) app.dispatchCommand(UiCommand::Down);
    app.dispatchCommand(UiCommand::Left);
    MB_REQUIRE(app.playbackMode() == movieblast::core::PlaybackMode::Vlc,
               "Playback Settings exposes the mode selector");
    app.renderSingleFrame();
    MB_REQUIRE(app.openVideoResource(second), "Open another movie");
    MB_REQUIRE(app.playbackMode() == movieblast::core::PlaybackMode::Auto, "Mode preference is per movie");
    MB_REQUIRE(app.openVideoResource(first), "Reopen first movie");
    MB_REQUIRE(app.playbackMode() == movieblast::core::PlaybackMode::Vlc, "Saved mode restored on reopen");
    app.shutdown();
    std::filesystem::remove_all(root);
}

void testMovieBrowserFiltersAndCustomPlaybackActions() {
    const auto root = std::filesystem::temp_directory_path() / "movieblast_browser_actions_test";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    LaunchOptions options;
    options.dataDirOverride = root;
    options.hidden = true;
    options.useMockEngine = true;
    MovieBlastApp app;
    std::string error;
    MB_REQUIRE(app.initialize(options, &error), "Initialize browser policy test: " + error);
    const auto directory = app.fileSystem().localResource(root);
    MB_REQUIRE(directory.child("movie.mkv").writeText("FAKE_VIDEO").ok(), "Create movie");
    MB_REQUIRE(directory.child("notes.txt").writeText("text").ok(), "Create unrelated file");
    MB_REQUIRE(directory.child("movie.srt").writeText("").ok(), "Create subtitle");
    MB_REQUIRE(directory.child("folder").mkdir().ok(), "Create folder");
    auto& browser = *app.browserController();
    MB_REQUIRE(browser.actions() == kitfs::ui::Actions::NONE, "MovieBlast opts out of built-in file-management actions");
#if KITFS_UI_HAS_TTF
    MB_REQUIRE(app.browserView()->usesSmoothFonts(), "Browser uses Kit2D smooth fonts when available");
#endif
    MB_REQUIRE(browser.openUri(directory.uri()), "Browse local movie directory");
    int movieIndex = -1;
    for (std::size_t i = 0; i < browser.rows().size(); ++i) {
        const auto& row = browser.rows()[i];
        MB_REQUIRE(row.label != "notes.txt" && row.label != "movie.srt", "Video filter removes unrelated files");
        if (row.label == "movie.mkv") movieIndex = static_cast<int>(i);
    }
    MB_REQUIRE(movieIndex >= 0, "Movie remains visible");
    browser.focusFileRow(movieIndex);
    const auto actions = browser.visibleActions();
    MB_REQUIRE(actions.size() == 2 && browser.actionText(actions[0]) == "Play" &&
               browser.actionText(actions[1]) == "Play from Beginning", "Only the two custom playback actions appear");
    const auto movie = directory.child("movie.mkv");
    app.config().setResumePositionMs(movie.uriString(), 45000);
    MB_REQUIRE(browser.activateCustomAction("play"), "Play custom action");
    MB_REQUIRE(app.mediaEngine()->currentTimeMs() == 45000, "Play restores the saved position");
    app.dispatchCommand(UiCommand::Back);
    browser.focusFileRow(movieIndex);
    MB_REQUIRE(browser.activateCustomAction("play-from-beginning"), "Play from Beginning custom action");
    MB_REQUIRE(app.mediaEngine()->currentTimeMs() == 0, "Play from Beginning ignores the saved position");
    app.renderSingleFrame();
    app.shutdown();
    std::filesystem::remove_all(root);
}

void testSubtitleDensityUsesPhysicalPixels() {
    AppPlatform platform;
    PlatformConfig config;
    config.hidden = true;
    config.width = 1920;
    config.height = 1080;
    std::string error;
    MB_REQUIRE(platform.initialize(config, &error), "Initialize subtitle density test: " + error);
    platform.graphics().setLogicalSize(640, 360);
    const auto logical = platform.graphics().getLogicalSize();
    const auto physical = platform.physicalOutputSize();
    MB_REQUIRE(logical.x == 640 && logical.y == 360, "Logical UI is smaller than the display");
    MB_REQUIRE(physical.x >= 1920 && physical.y >= 1080,
               "Subtitle resolution follows the physical output instead of the scaled logical UI");
    platform.shutdown();
}

void testTvRemoteKeysReachFocusedTextFields() {
    AppPlatform platform;
    PlatformConfig config;
    config.hidden = true;
    std::string err;
    MB_REQUIRE(platform.initialize(config, &err), "Initialize remote input test: " + err);
    (void)platform.pollEvents();
    kit2d::testing::pushKey(kit2d::Key::Select);
    const auto select = platform.pollEvents(/*textEntryActive=*/true);
    MB_REQUIRE(select.commands.size() == 1 && select.commands.front() == UiCommand::Confirm,
               "Android DPAD_CENTER/Select activates text fields");
    kit2d::testing::pushKey(kit2d::Key::Back);
    const auto back = platform.pollEvents(true);
    MB_REQUIRE(back.commands.size() == 1 && back.commands.front() == UiCommand::Back,
               "Android Back reaches a focused text field");
    kit2d::testing::pushKey(kit2d::Key::Space);
    const auto space = platform.pollEvents(true);
    MB_REQUIRE(space.commands.empty() && space.text.typedChars == std::vector<char> { ' ' },
               "Space remains text when editing credentials");
    for (int i = 0; i < 100; ++i) kit2d::testing::pushKey(kit2d::Key::Right, true, true);
    const auto repeats = platform.pollEvents(false);
    MB_REQUIRE(repeats.seekEdges.empty(), "Key-repeat floods never enqueue seek steps");
    platform.setRemoteSeekMode(movieblast::core::RemoteSeekMode::Cec);
    kit2d::testing::pushKey(kit2d::Key::Right);
    const auto cecKeyboard = platform.pollEvents(false);
    MB_REQUIRE(cecKeyboard.seekEdges.size() == 1 && cecKeyboard.seekEdges.front().discrete,
               "Forced CEC mode also covers inputs outside the Java remote bridge");
    platform.shutdown();
}

void testCoalescedRemoteReleaseStopsSeekImmediately() {
    movieblast::core::SegmentSeekController seek;
    seek.reset(7200000, 3600000);
    movieblast::core::SeekRepeatGate gate;
    int active = 0;
    auto remoteFrame = [&](std::uint32_t snapshot) {
        FrameEvents frame;
        appendRemoteDirectionEvents(frame, active, snapshot, movieblast::core::RemoteSeekMode::Normal);
        for (const auto& edge : frame.seekEdges) gate.onPhysicalDirection(edge.direction, edge.pressed, seek);
        return frame;
    };
    remoteFrame(2u | (2u << 2u) | (2u << 4u)); // Right pressed and held.
    for (int i = 0; i < 60; ++i) {
        const auto repeats = remoteFrame(2u | (2u << 4u));
        MB_REQUIRE(repeats.seekEdges.empty(), "Current held snapshots do not queue duplicate presses");
        gate.tickWithAutoCommit(0.016f, seek);
    }
    const int target = seek.targetSegment();
    remoteFrame(2u << 4u); // Latest state is released, regardless of earlier repeats.
    MB_REQUIRE(!gate.isAnyHeld(), "Live release clears hold immediately");
    int commits = 0;
    for (int i = 0; i < 120; ++i) {
        remoteFrame(2u << 4u);
        const auto result = gate.tickWithAutoCommit(0.016f, seek);
        MB_REQUIRE(!result.stepped && seek.targetSegment() == target, "No continued seek after release");
        if (result.autoCommittedMs) ++commits;
    }
    MB_REQUIRE(commits == 1, "Release commits exactly one seek after settling");
    const auto tap = remoteFrame((2u << 2u) | (2u << 4u));
    MB_REQUIRE(tap.commands.size() == 1 && tap.seekEdges.size() == 2 && !gate.isAnyHeld(),
               "A queued tap burst coalesces into one press/release pair");
    MB_REQUIRE(seek.targetSegment() == target + 1, "Coalesced short taps move one segment, not to the end");
}

void testNormalKeepsHoldSeekingForHdmiRemotes() {
    for (const auto mode : { movieblast::core::RemoteSeekMode::Normal }) {
        movieblast::core::SegmentSeekController seek;
        seek.reset(7200000, 3600000);
        movieblast::core::SeekRepeatGate gate;
        int active = 0;
        auto consume = [&](std::uint32_t snapshot) {
            FrameEvents frame;
            appendRemoteDirectionEvents(frame, active, snapshot, mode);
            for (const auto& edge : frame.seekEdges) {
                MB_REQUIRE(!edge.discrete, "Normal remains available for HDMI hold seeking");
                gate.onPhysicalDirection(edge.direction, edge.pressed, seek);
            }
            return frame;
        };
        constexpr std::uint32_t hdmi = 64;
        consume(hdmi | 2u | (2u << 2u) | (2u << 4u));
        MB_REQUIRE(seek.targetTimeMs() == 3610000 && gate.isAnyHeld(), "Initial HDMI press seeks ten seconds");
        for (int i = 0; i < 60; ++i) {
            consume(hdmi | 2u | (2u << 4u));
            gate.tickWithAutoCommit(0.016f, seek);
        }
        MB_REQUIRE(seek.targetTimeMs() > 3610000, "A held HDMI remote advances without more clicks");
        const auto beforeClick = seek.targetTimeMs();
        const auto click = consume(hdmi | 2u | (2u << 2u) | (2u << 4u));
        MB_REQUIRE(click.seekEdges.size() == 2 && seek.targetTimeMs() == beforeClick + 10000,
                   "A release and new press between frames produces a new ten-second step");
        consume(hdmi | (2u << 4u));
        const auto releasedTarget = seek.targetTimeMs();
        int commits = 0;
        for (int i = 0; i < 90; ++i) {
            const auto result = gate.tickWithAutoCommit(0.016f, seek);
            MB_REQUIRE(!result.stepped && seek.targetTimeMs() == releasedTarget,
                       "HDMI release stops movement in Normal");
            if (result.autoCommittedMs) ++commits;
        }
        MB_REQUIRE(commits == 1, "Normal commits once after HDMI release");
    }
}

void testCecModeIgnoresFreshRepeatsAndCommitsOnlyOnOk() {
    const auto root = std::filesystem::temp_directory_path() / "movieblast_cec_seek_test";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    LaunchOptions options;
    options.dataDirOverride = root;
    options.hidden = true;
    options.useMockEngine = true;
    MovieBlastApp app;
    std::string error;
    MB_REQUIRE(app.initialize(options, &error), "Initialize CEC test: " + error);
    const auto video = app.fileSystem().localResource(root / "movie.mkv");
    MB_REQUIRE(video.writeText("FAKE_VIDEO").ok() && app.openVideoResource(video), "Open test movie");
    auto* engine = dynamic_cast<MockMediaEngine*>(app.mediaEngine());
    MB_REQUIRE(engine, "Mock engine available");
    engine->advanceSimulatedMs(10000);
    app.tickFrame(0.016f);
    MB_REQUIRE(app.config().remoteSeekMode() == movieblast::core::RemoteSeekMode::Cec,
               "CEC is the default for a fresh configuration");
    int active = 0;
    auto snapshot = [&](std::uint32_t value) {
        FrameEvents frame;
        // Existing installations saved as Auto also get the default CEC behavior.
        appendRemoteDirectionEvents(frame, active, value);
        for (const auto& edge : frame.seekEdges) app.dispatchSeekEdge(edge.direction, edge.pressed, edge.discrete);
        return frame;
    };
    constexpr std::uint32_t cec = 64;
    snapshot(cec | 2u | (2u << 2u) | (2u << 4u));
    MB_REQUIRE(app.seekController().targetTimeMs() == 20000, "First CEC press previews ten seconds");
    MB_REQUIRE(!app.seekRepeatGate().isAnyHeld(), "CEC never arms timer-driven hold seeking");
    for (int i = 0; i < 300; ++i) {
        const auto repeated = snapshot(cec | 2u | (2u << 4u));
        MB_REQUIRE(repeated.seekEdges.empty(), "Fresh CEC repeat timestamps produce no new seek actions");
        app.tickFrame(0.05f);
    }
    MB_REQUIRE(app.seekController().targetTimeMs() == 20000 && engine->seekHistory().empty(),
               "Preview stays fixed and does not auto-commit while awaiting OK");
    app.dispatchCommand(UiCommand::Back);
    auto tap = [&](int direction) {
        const unsigned bit = direction < 0 ? 1u : 2u;
        snapshot(cec | (bit << 2u) | (bit << 4u));
    };
    constexpr std::int64_t targets[] = { 20000, 30000, 60000, 120000, 420000 };
    for (auto target : targets) {
        tap(+1);
        MB_REQUIRE(app.seekController().targetTimeMs() == target, "Rapid distinct presses follow 10, 10, 30, 60, 300s pattern");
    }
    tap(-1);
    MB_REQUIRE(app.seekController().targetTimeMs() == 410000, "Reversal makes a fine ten-second correction");
    app.renderSingleFrame();
    app.dispatchCommand(UiCommand::Confirm);
    MB_REQUIRE(engine->seekHistory() == std::vector<std::int64_t> { 410000 }, "OK issues exactly one media seek");
    tap(-1);
    app.dispatchCommand(UiCommand::Back);
    MB_REQUIRE(!app.seekController().isScrubbing() && engine->seekHistory().size() == 1,
               "Back cancels a preview without seeking");
    app.dispatchCommand(UiCommand::Up);
    for (int i = 0; i < 6; ++i) app.dispatchCommand(UiCommand::Down);
    app.dispatchCommand(UiCommand::Right); // CEC -> Auto.
    MB_REQUIRE(app.config().remoteSeekMode() == movieblast::core::RemoteSeekMode::Auto,
               "Playback Settings exposes CEC/Auto/Normal seeking mode");
    app.renderSingleFrame();
    app.shutdown();
    std::filesystem::remove_all(root);
}

void testControlsAndTimelineRenderWhilePlaybackSeekIsBlocked() {
    using namespace movieblast::test;
    using namespace std::chrono_literals;
    const auto root = std::filesystem::temp_directory_path() / "movieblast_nonblocking_ui_test";
    std::filesystem::remove_all(root);
    const auto control = std::make_shared<SlowPlaybackControl>();
    LaunchOptions options;
    options.dataDirOverride = root;
    options.hidden = true;
    options.useMockEngine = true; // Synthetic preview worker, independent of the blocked playback backend.
    options.mediaEngineFactory = [control] {
        return std::make_unique<AsyncMediaEngine>([control](auto) {
            return std::make_unique<SlowMediaBackend>(control);
        });
    };
    MovieBlastApp app;
    ReleasePlaybackGates cleanup { control };
    std::string error;
    MB_REQUIRE(app.initialize(options, &error), "Initialize nonblocking UI test: " + error);
    app.setRemoteSeekMode(movieblast::core::RemoteSeekMode::Normal);
    MB_REQUIRE(app.openDirectStreamUrl("test://movie", "Movie"), "Queue playback");
    MB_REQUIRE(waitFor([&] { return app.mediaEngine()->state() == PlaybackState::Playing; }), "Playback is ready");
    app.tickFrame(0.016f);
    control->seek.block();
    app.dispatchSeekEdge(+1, true);
    app.dispatchSeekEdge(+1, false);
    app.dispatchCommand(UiCommand::Confirm);
    MB_REQUIRE(waitFor([&] { return control->seek.entered.load(); }), "Playback worker is stalled seeking");
    const auto start = std::chrono::steady_clock::now();
    app.dispatchSeekEdge(+1, true);
    for (int i = 0; i < 12; ++i) {
        app.tickFrame(0.016f);
        app.renderSingleFrame();
    }
    app.dispatchSeekEdge(+1, false);
    const auto releasedTarget = app.seekController().targetTimeMs();
    MB_REQUIRE(releasedTarget >= 20000, "Controls move the preview while playback is blocked");
    for (int i = 0; i < 80; ++i) app.tickFrame(0.016f);
    MB_REQUIRE(!app.seekRepeatGate().isAnyHeld() && app.seekController().targetTimeMs() == releasedTarget,
               "Release stops timeline movement even while the player is still blocked");
    app.dispatchCommand(UiCommand::Back); // Cancel scrub
    MB_REQUIRE(!app.seekController().isScrubbing(), "First Back cancels scrub");
    app.dispatchCommand(UiCommand::Back); // Close playback
    MB_REQUIRE(app.currentScreen() == AppScreen::Browser, "Back can close playback without waiting for a seek");
    MB_REQUIRE(std::chrono::steady_clock::now() - start < 500ms,
               "Input, timeline rendering and close remain responsive during a stalled backend call");
    control->seek.release();
    app.shutdown();
    MB_REQUIRE(!control->wrongThread && !control->seek.timedOut, "All playback calls stayed on the worker");
    std::filesystem::remove_all(root);
}

void testFileBlastFallbackAfterAsynchronousOpenFailure() {
    using namespace movieblast::test;
    const auto root = std::filesystem::temp_directory_path() / "movieblast_async_handoff_test";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    const auto control = std::make_shared<SlowPlaybackControl>();
    control->failResource = true;
    LaunchOptions options;
    options.dataDirOverride = root;
    options.hidden = true;
    options.useMockEngine = true;
    options.mediaEngineFactory = [control] {
        return std::make_unique<AsyncMediaEngine>([control](auto) { return std::make_unique<SlowMediaBackend>(control); });
    };
    MovieBlastApp app;
    ReleasePlaybackGates cleanup { control };
    std::string error;
    MB_REQUIRE(app.initialize(options, &error), "Initialize async handoff test: " + error);
    const auto source = app.fileSystem().localResource(root / "clip.mkv");
    MB_REQUIRE(source.writeText("FAKE_VIDEO").ok(), "Create original source");
    movieblast::core::LaunchHandoffRequest handoff;
    handoff.mediaUri = source.uriString();
    handoff.fallbackStreamUrl = "http://127.0.0.1:49123/test/clip.mkv";
    handoff.displayTitle = "Clip";
    MB_REQUIRE(app.applyLaunchHandoff(handoff), "Accept asynchronous handoff");
    MB_REQUIRE(waitFor([&] {
        app.tickFrame(0.016f);
        std::lock_guard lock(control->mutex);
        return !control->urls.empty() && app.mediaEngine()->state() == PlaybackState::Playing;
    }), "Backend failure automatically opens the FileBlast HTTP fallback");
    MB_REQUIRE(app.activeMediaKey() == source.uriString() && app.activeVideoTitle() == "Clip",
               "Asynchronous fallback retains the original movie identity");
    app.shutdown();
    std::filesystem::remove_all(root);
}

void testPreviewRequestsAreBatchedAfterInputAndDroppedOnCancelOrCommit() {
    const auto root = std::filesystem::temp_directory_path() / "movieblast_preview_batch_test";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    LaunchOptions options;
    options.dataDirOverride = root;
    options.hidden = true;
    options.useMockEngine = true;
    MovieBlastApp app;
    std::string error;
    MB_REQUIRE(app.initialize(options, &error), "Initialize preview batching: " + error);
    const auto video = app.fileSystem().localResource(root / "movie.mkv");
    MB_REQUIRE(video.writeText("FAKE_VIDEO").ok(), "Write preview batching fixture");
    MB_REQUIRE(app.openVideoResource(video), "Open preview batching movie");
    auto* engine = dynamic_cast<MockMediaEngine*>(app.mediaEngine());
    MB_REQUIRE(engine, "Mock engine active");
    app.tickFrame(0.016f);
    for (const bool discrete : {false, true}) {
        app.setRemoteSeekMode(discrete ? movieblast::core::RemoteSeekMode::Cec : movieblast::core::RemoteSeekMode::Normal);
        auto press = [&] {
            app.dispatchSeekEdge(+1, true, discrete);
            app.dispatchSeekEdge(+1, false, discrete);
        };
        const auto revision = app.thumbnailService().priorityRequestRevision();
        const auto seeks = engine->seekHistory().size();
        for (int i = 0; i < 12; ++i) press();
        const auto target = app.seekController().targetSegment();
        MB_REQUIRE(app.thumbnailService().priorityRequestRevision() == revision,
                   "Input batches do not submit any thumbnail work");
        MB_REQUIRE(!app.seekRepeatGate().isAnyHeld(), "Release is processed before preview work");
        app.tickFrame(0.016f);
        MB_REQUIRE(app.thumbnailService().priorityRequestRevision() == revision,
                   "Seeking submits zero preview thumbnail work");
        MB_REQUIRE(app.seekController().targetSegment() == target && engine->seekHistory().size() == seeks,
                   "Frame preserves the chosen target without seeking the playback decoder");
        for (int i = 0; i < 40; ++i) app.tickFrame(0.016f);
        MB_REQUIRE(app.seekController().isScrubbing() && engine->seekHistory().size() == seeks,
                   "Idle frames wait for OK click and never auto-commit");
        MB_REQUIRE(app.thumbnailService().priorityRequestRevision() == revision,
                   "Idle frames submit zero preview priorities");
        app.dispatchCommand(UiCommand::Back);
        const auto afterCancel = app.thumbnailService().priorityRequestRevision();
        press();
        app.dispatchCommand(UiCommand::Back);
        app.tickFrame(0.016f);
        MB_REQUIRE(app.thumbnailService().priorityRequestRevision() == afterCancel && engine->seekHistory().size() == seeks,
                   "Cancel in the input batch does not seek");
        press();
        app.dispatchCommand(UiCommand::Confirm);
        app.tickFrame(0.016f);
        MB_REQUIRE(app.thumbnailService().priorityRequestRevision() == afterCancel && engine->seekHistory().size() == seeks + 1,
                   "OK click commits exactly one seek with zero preview work");
    }
    app.shutdown();
    std::filesystem::remove_all(root);
}

void runAll() {
    testPreviewRequestsAreBatchedAfterInputAndDroppedOnCancelOrCommit();
    testMovieBrowserFiltersAndCustomPlaybackActions();
    testSubtitleDensityUsesPhysicalPixels();
    testNormalKeepsHoldSeekingForHdmiRemotes();
    testControlsAndTimelineRenderWhilePlaybackSeekIsBlocked();
    testFileBlastFallbackAfterAsynchronousOpenFailure();
    testCecModeIgnoresFreshRepeatsAndCommitsOnlyOnOk();
    testTvRemoteKeysReachFocusedTextFields();
    testCoalescedRemoteReleaseStopsSeekImmediately();
    testPlaybackModeSwitchPreservesPositionAndPause();
    testEndToEndSmbRegisterBrowseNetflixSeekAndGreekSubtitles();
    testLanAutoListServersAndSaveCredentialsAutoReconnect();
    testPerMovieAudioAndSubtitlePrefsAndExternalVsInternalRules();
    testCyrillicCp1251FilenameEncodingAndPersistence();
    testPhoneMobileBrowserAndLeftRightTapSeekControls();
    testFileBlastHandoffCredentialTransferAndHttpStreamFallback();
}

} // namespace

int main() {
    return movieblast::test::runTestSuite("AppIntegrationTests", &runAll);
}
