#include "ui/MovieBlastApp.hpp"
#include "media/MockMediaEngine.hpp"
#include "media/AsyncMediaEngine.hpp"
#if MOVIEBLAST_HAS_LIBVLC
#include "media/VlcMediaEngine.hpp"
#endif
#include "subtitles/SubtitleRenderer.hpp"
#include <kit2d/core/BitmapFont.hpp>


#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <ctime>

namespace movieblast::ui {
using kit2d::BitmapFont;
namespace {

constexpr int kUiWidth = 1280;
constexpr int kUiHeight = 720;
constexpr int kPhoneWidth = 480;
constexpr int kPhoneHeight = 860;
constexpr int kSettingsRows = 7;

int settingsRowPitch(int height) {
    return std::clamp((height - 144) / kSettingsRows, 40, 52);
}

struct SourceProtoSpec {
    const char* scheme;
    const char* displayName;
    const char* placeholder;
    bool isRemote;
    bool isSmb;
};

constexpr std::array<SourceProtoSpec, 7> kSourceProtos { {
    { "smb", "SMB", "192.168.1.50/Movies OR 192.168.1.50", true, true },
    { "smbs", "SMBS", "192.168.1.50/Movies OR 192.168.1.50", true, true },
    { "webdavs", "WEBDAVS", "cloud.example.com/dav/movies", true, false },
    { "webdav", "WEBDAV", "nas.local/webdav/movies", true, false },
    { "ftp", "FTP", "nas.local/movies", true, false },
    { "ftps", "FTPS", "nas.local/movies", true, false },
    { "file", "LOCAL", "/Volumes/Movies", false, false },
} };

std::string trimCopy(std::string_view text) {
    std::size_t a = 0;
    while (a < text.size() && std::isspace(static_cast<unsigned char>(text[a]))) ++a;
    std::size_t b = text.size();
    while (b > a && std::isspace(static_cast<unsigned char>(text[b - 1]))) --b;
    return std::string(text.substr(a, b - a));
}

std::string toLowerCopy(std::string_view sv) {
    std::string out(sv);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

std::string truncateText(std::string_view text, std::size_t maxChars) {
    return kit2d::truncateUtf8(text, maxChars);
}

std::string sanitizeId(std::string_view label) {
    std::string out = "src_";
    for (unsigned char ch : label) {
        if (std::isalnum(ch)) out.push_back(static_cast<char>(std::tolower(ch)));
        else if (ch == ' ' || ch == '-' || ch == '_') out.push_back('_');
    }
    if (out.size() <= 4) out += std::to_string(static_cast<long long>(std::time(nullptr)));
    return out;
}

bool pointInRect(float px, float py, const kit2d::Rect& r) noexcept {
    return px >= static_cast<float>(r.x) && px < static_cast<float>(r.x + r.width) &&
        py >= static_cast<float>(r.y) && py < static_cast<float>(r.y + r.height);
}

void drawPanel(kit2d::Graphics& g, const kit2d::Rect& r, bool focused, bool accentFill = false) {
    if (accentFill) {
        g.setColor(229, 9, 20, 235);
    } else if (focused) {
        g.setColor(44, 48, 60, 245);
    } else {
        g.setColor(22, 24, 32, 235);
    }
    g.fillRect(r);

    if (focused) {
        g.setColor(229, 9, 20, 255);
        g.drawRect(r);
        g.drawRect({ r.x + 1, r.y + 1, r.width - 2, r.height - 2 });
    } else {
        g.setColor(58, 64, 78, 255);
        g.drawRect(r);
    }
}

kitfs::ui::Theme makeCinemaTheme() {
    kitfs::ui::Theme t;
    t.background = { 11, 13, 18, 255 };
    t.headerBg = { 16, 18, 24, 255 };
    t.panelBg = { 18, 20, 28, 255 };
    t.panelBorder = { 48, 52, 66, 255 };
    t.panelBorderFocused = { 229, 9, 20, 255 };

    t.rowIdle = { 20, 22, 30, 255 };
    t.rowAlt = { 24, 26, 36, 255 };
    t.rowFocused = { 46, 24, 30, 255 };
    t.rowSelected = { 34, 62, 54, 255 };
    t.rowSelectedFocused = { 48, 92, 78, 255 };

    t.actionIdle = { 24, 27, 36, 255 };
    t.actionFocused = { 160, 18, 26, 255 };
    t.actionActive = { 34, 88, 74, 255 };
    t.actionDisabled = { 16, 18, 24, 255 };

    t.accent = { 229, 9, 20, 255 };
    t.accentWarm = { 245, 182, 66, 255 };
    t.success = { 74, 222, 128, 255 };
    t.textPrimary = { 245, 247, 250, 255 };
    t.textSecondary = { 186, 194, 208, 255 };
    t.textMuted = { 126, 134, 150, 255 };
    t.modalBg = { 18, 20, 28, 255 };
    t.inputBg = { 11, 13, 18, 255 };
    return t;
}

std::filesystem::path resolveDefaultDataDir() {
    try {
        return kit2d::preferencePath("movieblast", "movieblast");
    } catch (const kit2d::Err& error) {
        kit2d::logWarning(error.what());
        return std::filesystem::current_path() / "movieblast-data";
    }
}

} // namespace

MovieBlastApp::MovieBlastApp() = default;

MovieBlastApp::~MovieBlastApp() {
    shutdown();
}

kitfs::ui::BrowserController* MovieBlastApp::browserController() noexcept {
    return browserView_ ? &browserView_->controller() : nullptr;
}

bool MovieBlastApp::isPhoneLayout() const noexcept {
    return browserView_ ? browserView_->isPhoneLayout() : false;
}

void MovieBlastApp::setLayoutPreference(core::LayoutPreference pref) {
    layoutPref_ = pref;
    applyEffectiveLayoutMode();
    if (config_) {
        config_->setLayoutPreference(pref);
        config_->save();
    }
    statusBanner_ = "LAYOUT: " + std::string(core::layoutPreferenceDisplayName(pref));
    statusBannerTimer_ = 2.6f;
}

void MovieBlastApp::applyEffectiveLayoutMode() {
    if (!browserView_) return;
    switch (layoutPref_) {
    case core::LayoutPreference::Tv:
        browserView_->setLayoutMode(kitfs::ui::LayoutMode::Tv);
        break;
    case core::LayoutPreference::Phone:
        browserView_->setLayoutMode(kitfs::ui::LayoutMode::Phone);
        break;
    case core::LayoutPreference::Auto:
        if (detectedFormFactor_ == kit2d::DeviceFormFactor::Tv) {
            browserView_->setLayoutMode(kitfs::ui::LayoutMode::Tv);
        } else if (detectedFormFactor_ == kit2d::DeviceFormFactor::Phone) {
            browserView_->setLayoutMode(kitfs::ui::LayoutMode::Phone);
        } else {
            browserView_->setLayoutMode(kitfs::ui::LayoutMode::Auto);
        }
        break;
    }
}

kit2d::Point MovieBlastApp::computeLogicalUiSize() const {
    const auto win = platform_.windowSize();
    const int outW = win.x > 0 ? win.x : kUiWidth;
    const int outH = win.y > 0 ? win.y : kUiHeight;

    const bool usePhoneLogical = (layoutPref_ == core::LayoutPreference::Phone) ||
        (layoutPref_ == core::LayoutPreference::Auto &&
         (detectedFormFactor_ == kit2d::DeviceFormFactor::Phone ||
          outH > outW || outW < 820));

    if (!usePhoneLogical) {
        return { kUiWidth, kUiHeight };
    }

    if (outH >= outW) {
        const float aspect = static_cast<float>(outH) / static_cast<float>(std::max(1, outW));
        const int h = std::clamp(static_cast<int>(std::lround(480.0f * aspect)), 640, 1080);
        return { kPhoneWidth, h };
    }
    const float aspect = static_cast<float>(outW) / static_cast<float>(std::max(1, outH));
    const int w = std::clamp(static_cast<int>(std::lround(480.0f * aspect)), 640, 800);
    return { w, 480 };
}

bool MovieBlastApp::initialize(const LaunchOptions& options, std::string* errorOut) {
    options_ = options;
    detectedFormFactor_ = kit2d::deviceFormFactor();

    const auto dataDir = options.dataDirOverride.empty()
        ? resolveDefaultDataDir()
        : options.dataDirOverride;
#if defined(__ANDROID__)
    {
        std::error_code ec;
        const auto tmpDir = dataDir / "tmp";
        std::filesystem::create_directories(tmpDir, ec);
        if (!ec) {
            setenv("TMPDIR", tmpDir.c_str(), 1);
        }
        std::filesystem::create_directories(dataDir, ec);
        if (!ec) {
            setenv("HOME", dataDir.c_str(), 1);
            setenv("VLC_DATA_PATH", dataDir.c_str(), 1);
        }
    }
#endif
    config_ = std::make_unique<core::PlayerConfig>(dataDir);
    config_->load();

    layoutPref_ = options.layoutOverride.value_or(config_->layoutPreference());
    const bool startAsPhone = (layoutPref_ == core::LayoutPreference::Phone) ||
        (layoutPref_ == core::LayoutPreference::Auto &&
         detectedFormFactor_ == kit2d::DeviceFormFactor::Phone);

    platform::PlatformConfig pcfg;
    pcfg.windowTitle = "MovieBlast";
    pcfg.width = options.windowWidthOverride > 0
        ? options.windowWidthOverride
        : (startAsPhone ? kPhoneWidth : kUiWidth);
    pcfg.height = options.windowHeightOverride > 0
        ? options.windowHeightOverride
        : (startAsPhone ? kPhoneHeight : kUiHeight);
    pcfg.fullscreen = options.fullscreen ||
        detectedFormFactor_ == kit2d::DeviceFormFactor::Tv;
    pcfg.hidden = options.hidden;
    if (!platform_.initialize(pcfg, errorOut)) {
        return false;
    }
    platform_.setRemoteSeekMode(config_->remoteSeekMode());

    logicalW_ = pcfg.width;
    logicalH_ = pcfg.height;
    uiViewport_ = kit2d::Viewport {
        static_cast<float>(logicalW_),
        static_cast<float>(logicalH_),
        kit2d::Viewport::Fit
    };
    uiViewport_.update(logicalW_, logicalH_);

    (void)fileSystem_.credentials().enablePersistence(config_->credentialsVaultPath());
    (void)fileSystem_.favourites().enablePersistence(config_->favouritesPath());

    selectedSubEncoding_ = subtitles::encodingFromKey(
        options.initialSubtitleEncoding.empty()
            ? config_->defaultSubtitleEncoding()
            : options.initialSubtitleEncoding
    );
    selectedFsEncoding_ = kitfs::textEncodingFromKey(
        options.initialFilenameEncoding.empty()
            ? config_->defaultFilenameEncoding()
            : options.initialFilenameEncoding
    );
    fileSystem_.setFallbackFilenameEncoding(selectedFsEncoding_);

    configureDefaultMounts();

    kitfs::ui::BrowserConfig browser;
    browser.title = "MOVIEBLAST";
    browser.addSourceLabel = "Add SMB / WebDAVS / FTP / Local Source";
    browser.theme = makeCinemaTheme();
    browser.content = browserOptions();
    browser.asyncOperations = !options.hidden;
    auto& callbacks = browser.callbacks;
    callbacks.onOpenFile = [this](kitfs::Resource resource) {
        handleBrowserFileOpened(std::move(resource));
    };
    callbacks.onRequestAddSource = [this]() {
        openAddSourceModal();
    };
    callbacks.onDiscoveredServerOpened = [this](const kitfs::DiscoveredServer& srv) {
        statusBanner_ = "CONNECTED TO LAN SERVER: " + srv.name;
        statusBannerTimer_ = 2.5f;
    };
    callbacks.onRequestClose = [this]() {
        if (browserMode_ == BrowserModeKind::PickSubtitle && activeVideo_.valid()) {
            browserMode_ = BrowserModeKind::PickVideo;
            screen_ = AppScreen::Player;
        } else {
            running_ = false;
        }
    };
    callbacks.onCopyPathToClipboard = kit2d::setClipboardText;
    browserView_ = std::make_unique<kitfs::ui::BrowserView>(fileSystem_, std::move(browser));
    browserView_->prepare();
    applyEffectiveLayoutMode();
    browserView_->controller().openSourcesRoot();

    if (options.mediaEngineFactory) engine_ = options.mediaEngineFactory();
#if MOVIEBLAST_HAS_LIBVLC
    if (!engine_ && !options.useMockEngine) {
        engine_ = std::make_unique<media::AsyncMediaEngine>([](auto frames) {
            return std::make_unique<media::VlcMediaEngine>(std::move(frames));
        });
    }
#endif
    if (!engine_) {
        engine_ = std::make_unique<media::MockMediaEngine>();
    }

    thumbnails_ = std::make_unique<media::ThumbnailService>(
        config_->thumbCacheDir(),
        options.useMockEngine || !MOVIEBLAST_HAS_LIBVLC
    );

    screen_ = AppScreen::Browser;

    bool handledInitialLaunch = false;
    if (!options.handoffFilePath.empty()) {
        std::string handoffErr;
        if (auto handoff = core::readHandoffFile(options.handoffFilePath, /*deleteAfterRead=*/true, &handoffErr);
            handoff.has_value()) {
            handledInitialLaunch = true;
            (void)applyLaunchHandoff(*handoff);
        } else {
            statusBanner_ = "HANDOFF ERROR: " + handoffErr;
            statusBannerTimer_ = 4.0f;
        }
    }
    // On Android, pending intent handoffs are polled in run() after Kit2D renders the initial frame,
    // preventing a black screen while connecting to SMB/remote servers.
    if (!handledInitialLaunch && !options.initialMediaUriOrPath.empty()) {
        auto res = fileSystem_.resolve(options.initialMediaUriOrPath);
        if (res.ok()) {
            if (openVideoResource(*res) && !options.initialSubtitleUriOrPath.empty()) {
                if (auto subRes = fileSystem_.resolve(options.initialSubtitleUriOrPath); subRes.ok()) {
                    loadExternalSubtitleResource(*subRes, selectedSubEncoding_);
                }
            }
        } else {
            statusBanner_ = "OPEN ERROR: " + res.error().message;
            statusBannerTimer_ = 4.0f;
        }
    }

    running_ = true;
    return true;
}

void MovieBlastApp::configureDefaultMounts() {
    // Load persisted SMB / WebDAVS / FTP / Local mounts first so network shares appear right at the top!
    config_->applyMountsTo(fileSystem_);

    auto addEnvMount = [&](const char* envVar, const char* id, const char* label) {
        if (const char* uri = std::getenv(envVar); uri && uri[0] != '\0') {
            if (!fileSystem_.findMount(id).has_value()) {
                kitfs::MountConfig m;
                m.id = id;
                m.label = label;
                m.rootUri = uri;
                m.requiresCredentials = false;
                (void)fileSystem_.addMount(std::move(m));
            }
        }
    };
    addEnvMount("KITFS_SMB_URL", "env_smb", "SMB Share");
    addEnvMount("KITFS_WEBDAV_URL", "env_webdav", "WebDAV Share");
    addEnvMount("KITFS_FTP_URL", "env_ftp", "FTP Server");

    int cliIdx = 0;
    for (const auto& [label, uri] : options_.initialMounts) {
        kitfs::MountConfig m;
        m.id = "cli_" + std::to_string(++cliIdx);
        m.label = label.empty() ? m.id : label;
        m.rootUri = uri;
        m.requiresCredentials = false;
        (void)fileSystem_.addMount(std::move(m));
    }

    std::error_code ec;
    auto addLocal = [&](const char* id, const char* label, const std::filesystem::path& p, bool force = false) {
        if (!force && !std::filesystem::exists(p, ec)) return;
        kitfs::MountConfig m;
        m.id = id;
        m.label = label;
        m.rootUri = kitfs::Uri::fromLocalPath(p).toString(false);
        (void)fileSystem_.addMount(std::move(m));
    };

#if defined(__ANDROID__)
    addLocal("shared_storage", "Phone Storage", "/storage/emulated/0", true);
    addLocal("android_movies", "Movies", "/storage/emulated/0/Movies");
    addLocal("android_downloads", "Downloads", "/storage/emulated/0/Download");
    addLocal("android_dcim", "Camera & Videos (DCIM)", "/storage/emulated/0/DCIM");
#else
    if (const char* home = std::getenv("HOME"); home && home[0] != '\0') {
        addLocal("local_home", "Home Folder", home);
    }
    addLocal("local_root", "Local Disk (/)", "/");
#endif
}

bool MovieBlastApp::isTextEntryActive() const noexcept {
    if (screen_ == AppScreen::Browser && addSourceModal_.open && !addSourceModal_.oskOpen) {
        return addSourceModal_.focusedField == AddSourceModalState::Field::Label ||
            addSourceModal_.focusedField == AddSourceModalState::Field::Location ||
            addSourceModal_.focusedField == AddSourceModalState::Field::Username ||
            addSourceModal_.focusedField == AddSourceModalState::Field::Password ||
            addSourceModal_.focusedField == AddSourceModalState::Field::Domain;
    }
    if (screen_ == AppScreen::Browser && browserView_) {
        return browserView_->controller().wantsTextInput();
    }
    return false;
}

int MovieBlastApp::run() {
    int frames = 0;
    auto last = std::chrono::steady_clock::now();

    while (running_) {
        const auto now = std::chrono::steady_clock::now();
        const float dt = std::clamp(
            std::chrono::duration<float>(now - last).count(),
            0.0f,
            0.1f
        );
        last = now;

        const bool simTouch = isPhoneLayout() && !(screen_ == AppScreen::Browser && addSourceModal_.open);
        const auto events = platform_.pollEvents(isTextEntryActive(), simTouch);
        if (events.input.quitRequested) {
            running_ = false;
            break;
        }
        if (events.focusLost) {
            seekGate_.releaseAll();
            playerTouch_ = {};
            pendingTapTimer_ = 0.0f;
            pendingTapZone_ = 0;
        }
        if (events.input.enteredBackground) {
            isBackgrounded_ = true;
        }
        if (events.input.enteredForeground) {
            isBackgrounded_ = false;
        }
        if (auto pendingHandoff = platform_.pollPendingHandoff(); pendingHandoff.has_value()) {
            (void)applyLaunchHandoff(*pendingHandoff);
        }
        if (events.input.renderReset && browserView_) {
            try {
                browserView_->rebuildGraphics();
            } catch (const std::exception& ex) {
                kit2d::logError((std::string("Atlas rebuild error: ") + ex.what()).c_str());
            }
        }
        if (events.anyActivity && screen_ == AppScreen::Player) {
            hudVisibleTimer_ = 3.2f;
        }

        if (screen_ == AppScreen::Browser) {
            for (char ch : events.text.typedChars) dispatchTextChar(ch);
            if (events.text.backspacePressed) dispatchBackspace();
            dispatchPointers(events.input.pointerEvents);
            for (const auto cmd : events.commands) {
                dispatchCommand(cmd);
            }
        } else {
            // Player screen: route physical seek edges through zero-overshoot SeekRepeatGate!
            if (overlay_ == PlayerOverlay::None) {
                for (const auto& edge : events.seekEdges) {
                    dispatchSeekEdge(edge.direction, edge.pressed, edge.discrete);
                }
            }
            for (const auto cmd : events.commands) {
                // Left/Right in normal playback are handled by seekEdges above so hold/release
                // never double-steps or overshoots!
                if (overlay_ == PlayerOverlay::None &&
                    (cmd == platform::UiCommand::Left || cmd == platform::UiCommand::Right)) {
                    continue;
                }
                dispatchCommand(cmd);
            }
            dispatchPointers(events.input.pointerEvents);
        }

        if (browserView_) browserView_->controller().setNavigationHeld(
            screen_ == AppScreen::Browser && !addSourceModal_.open ? events.input.verticalNavigation : 0);
        tickFrame(dt);
        if (!isBackgrounded_) {
            try {
                renderFrame();
            } catch (const std::exception& ex) {
                kit2d::logError((std::string("Render error: ") + ex.what()).c_str());
            }
        }

        ++frames;
        if (options_.headlessFrames > 0 && frames >= options_.headlessFrames) {
            running_ = false;
        } else {
            kit2d::delay(16);
        }
    }

    shutdown();
    return 0;
}

void MovieBlastApp::shutdown() {
    seekGate_.releaseAll();
    pendingTapTimer_ = 0.0f;
    pendingTapZone_ = 0;
    if (thumbnails_) {
        thumbnails_->stop();
    }
    if (engine_) {
        if (!activeMediaKey_.empty()) {
            const std::int64_t pos = engine_->currentTimeMs();
            const std::int64_t dur = engine_->durationMs();
            if (dur > 0 && pos > 10000 && pos < dur - 15000) {
                config_->setResumePositionMs(activeMediaKey_, pos);
            } else if (dur > 0 && pos >= dur - 15000) {
                config_->clearResumePosition(activeMediaKey_);
            }
        }
        engine_->close();
    }
    if (config_) {
        config_->save();
    }
    browserView_.reset();
    // Joining workers is reserved for final shutdown. They must release their
    // Resource handles before the filesystem and its connections are destroyed.
    thumbnails_.reset();
    engine_.reset();
    fileSystem_.disconnectAll();
    stopSubtitlePreRenderWorker();
    subtitles::shutdownSubtitleRenderer();
    platform_.shutdown();
    running_ = false;
}

void MovieBlastApp::tickFrame(float dtSeconds) {
    if (statusBannerTimer_ > 0.0f) {
        statusBannerTimer_ = std::max(0.0f, statusBannerTimer_ - dtSeconds);
        if (statusBannerTimer_ <= 0.0f) {
            statusBanner_.clear();
        }
    }
    if (seekTapRippleTimer_ > 0.0f) {
        seekTapRippleTimer_ = std::max(0.0f, seekTapRippleTimer_ - dtSeconds);
        if (seekTapRippleTimer_ <= 0.0f) {
            seekTapRippleDir_ = 0;
        }
    }

    if (screen_ == AppScreen::Browser) {
        if (browserView_) {
            browserView_->tick(dtSeconds);
        }
        return;
    }

    // Long-press on Left/Right side of phone during playback engages accelerating hold-seek!
    if (overlay_ == PlayerOverlay::None && playerTouch_.active &&
        !playerTouch_.draggingTimeline && !playerTouch_.draggingOverlay &&
        !playerTouch_.holdSeekActive && playerTouch_.holdSeekDir != 0 && dtSeconds > 0.0f) {
        playerTouch_.holdSeconds += dtSeconds;
        if (playerTouch_.holdSeconds >= 0.28f) {
            pendingTapTimer_ = 0.0f;
            pendingTapZone_ = 0;
            playerTouch_.holdSeekActive = true;
            dispatchSeekEdge(playerTouch_.holdSeekDir, true);
            seekTapRippleDir_ = playerTouch_.holdSeekDir;
            seekTapRippleTimer_ = 0.75f;
        }
    }

    // Resolve single tap on Left/Right side as Pause/Resume if no second tap arrives in time.
    if (overlay_ == PlayerOverlay::None && pendingTapTimer_ > 0.0f) {
        if (playerTouch_.holdSeekActive || seek_.isScrubbing()) {
            pendingTapTimer_ = 0.0f;
            pendingTapZone_ = 0;
        } else {
            pendingTapTimer_ = std::max(0.0f, pendingTapTimer_ - dtSeconds);
            if (pendingTapTimer_ <= 0.0f) {
                pendingTapZone_ = 0;
                handlePlayerCommand(platform::UiCommand::Confirm);
            }
        }
    }

    // Player frame update
    if (overlay_ == PlayerOverlay::None && !cecScrubbing_) {
        const auto tickRes = seekGate_.tickWithAutoCommit(dtSeconds, seek_);
        if (tickRes.stepped) {
            hudVisibleTimer_ = 3.2f;
            thumbnailRequestPending_ = true;
        }
        if (tickRes.autoCommittedMs.has_value() && engine_) {
            thumbnailRequestPending_ = false;
            engine_->seekToMs(*tickRes.autoCommittedMs);
            engine_->play();
            lastRenderedSubtitleText_.clear();
            hudVisibleTimer_ = 2.0f;
        }
    }

    if (engine_) {
        engine_->update();
        if (engine_->state() == media::PlaybackState::Error && pendingStreamFallback_) {
            auto fallback = std::move(*pendingStreamFallback_);
            pendingStreamFallback_.reset();
            config_->setResumePositionMs(fallback.key, engine_->currentTimeMs());
            if (openDirectStreamUrl(fallback.url, fallback.title, fallback.key, fallback.protocol) &&
                !fallback.subtitle.empty()) {
                if (auto resource = fileSystem_.resolve(fallback.subtitle); resource) {
                    loadExternalSubtitleResource(*resource, selectedSubEncoding_);
                }
            }
        }
        if (auto notice = engine_->takePlaybackNotice(); !notice.empty()) {
            statusBanner_ = std::move(notice);
            statusBannerTimer_ = 4.0f;
            lastVideoFrameIndex_ = 0;
        }
        if (pauseAfterReopen_ && engine_->state() == media::PlaybackState::Playing) {
            engine_->pause();
            pauseAfterReopen_ = false;
        }
        applyPendingMediaTracks();

        const std::int64_t curMs = engine_->currentTimeMs();
        const std::int64_t durMs = engine_->durationMs();
        seek_.setPlaybackProgress(curMs, durMs);
        if (thumbnails_ && durMs > 0) {
            thumbnails_->updateDuration(durMs);
        }

        const auto playbackState = engine_->state();
        if (playbackState == media::PlaybackState::Playing || playbackState == media::PlaybackState::Paused) {
            if (auto frame = engine_->videoBuffer().acquireLatest(lastVideoFrameIndex_)) {
                platform_.uploadVideoFrame(*frame);
            }
        }

        if (hudVisibleTimer_ > 0.0f &&
            !seek_.isScrubbing() &&
            overlay_ == PlayerOverlay::None &&
            engine_->state() == media::PlaybackState::Playing) {
            hudVisibleTimer_ = std::max(0.0f, hudVisibleTimer_ - dtSeconds);
        }

        flushThumbnailRequests();
        updateActiveSubtitleTexture();
        if (seek_.isScrubbing()) {
            updateThumbnailTextureForActiveSegment();
        }
    }
}

void MovieBlastApp::openBrowser(BrowserModeKind mode) {
    thumbnailRequestPending_ = false;
    browserMode_ = mode;
    addSourceModal_.open = false;
    addSourceModal_.oskOpen = false;
    seekGate_.releaseAll();
    if (browserView_) {
        auto& ctrl = browserView_->controller();
        ctrl.setMode(kitfs::ui::BrowserMode::BrowseFiles);
        ctrl.setOptions(browserOptions());
        if (mode == BrowserModeKind::PickSubtitle) {
            ctrl.setHeaderTitle("SELECT SUBTITLE (.SRT / .SUB)");
            if (activeVideo_.valid()) {
                if (!ctrl.openUri(activeVideo_.parent().uri())) {
                    ctrl.openSourcesRoot();
                }
            }
        } else {
            ctrl.setHeaderTitle("MOVIEBLAST");
        }
    }
    screen_ = AppScreen::Browser;
}

kitfs::ui::BrowserOptions MovieBlastApp::browserOptions() {
    kitfs::ui::BrowserOptions content;
    content.actions = kitfs::ui::Actions::NONE;
    if (browserMode_ == BrowserModeKind::PickSubtitle) {
        content.filter = kitfs::ui::Filter::SRT | kitfs::ui::Filter::SUB;
    } else {
        content.filter = kitfs::ui::Filter::VIDEO;
        content.customActions = {
            { "play", "Play", [this](kitfs::Resource file) { (void)openVideoResource(std::move(file)); } },
            { "play-from-beginning", "Play from Beginning", [this](kitfs::Resource file) {
                (void)openVideoResource(std::move(file), true);
            } }
        };
    }
    return content;
}

void MovieBlastApp::handleBrowserFileOpened(kitfs::Resource resource) {
    if (browserMode_ == BrowserModeKind::PickSubtitle) {
        if (!subtitles::isSupportedSubtitleFilename(resource.name())) {
            statusBanner_ = "SELECT AN .SRT OR .SUB FILE";
            statusBannerTimer_ = 3.0f;
            return;
        }
        if (loadExternalSubtitleResource(resource, selectedSubEncoding_)) {
            browserMode_ = BrowserModeKind::PickVideo;
            screen_ = AppScreen::Player;
            overlay_ = PlayerOverlay::None;
            hudVisibleTimer_ = 3.0f;
        }
        return;
    }

    // Video selection
    if (subtitles::isSupportedSubtitleFilename(resource.name()) && activeVideo_.valid()) {
        if (loadExternalSubtitleResource(resource, selectedSubEncoding_)) {
            screen_ = AppScreen::Player;
        }
        return;
    }

    if (!media::isSupportedVideoFilename(resource.name())) {
        statusBanner_ = "UNSUPPORTED MEDIA FILE: " + resource.name();
        statusBannerTimer_ = 3.5f;
        return;
    }

    (void)openVideoResource(std::move(resource));
}

bool MovieBlastApp::openVideoResource(kitfs::Resource resource, bool fromBeginning) {
    if (!engine_ || !resource.valid()) {
        return false;
    }

    pauseAfterReopen_ = false;
    pendingStreamFallback_.reset();
    cecScrubbing_ = false;
    cecPressedMask_ = 0;
    cecStepper_.reset();
    const auto prefs = config_->moviePrefs(resource.uriString());
    selectedPlaybackMode_ = prefs && prefs->playbackMode ? *prefs->playbackMode : core::PlaybackMode::Auto;
    engine_->setPlaybackMode(selectedPlaybackMode_);
    seekGate_.releaseAll();
    pendingTapTimer_ = 0.0f;
    pendingTapZone_ = 0;
    if (thumbnails_) {
        thumbnails_->stop();
    }
    platform_.clearVideoFrame();
    platform_.clearThumbnail();
    platform_.clearSubtitle();
    lastVideoFrameIndex_ = 0;
    lastRenderedSubtitleText_.clear();
    activeExtSub_.reset();
    selectedEmbeddedSubTrackId_ = -1;
    pendingSavedAudioTrackId_.reset();
    pendingSavedEmbeddedSubTrackId_.reset();
    showSubtitles_ = false;
    discoveredSidecars_.clear();

    // Reset per-movie subtitle encoding back to default before loading this movie's saved prefs.
    selectedSubEncoding_ = subtitles::encodingFromKey(
        options_.initialSubtitleEncoding.empty()
            ? config_->defaultSubtitleEncoding()
            : options_.initialSubtitleEncoding
    );

    // Present an immediate loading frame on interactive launches so remote SMB/HTTP handshakes
    // never show a blank black screen while connecting.
    if (!options_.hidden && !isBackgrounded_) {
        activeVideoTitle_ = resource.displayName();
        activeVideoProtocol_ = resource.uri().protocol();
        screen_ = AppScreen::Player;
        hudVisibleTimer_ = 3.5f;
        statusBanner_ = "CONNECTING...";
        statusBannerTimer_ = 2.0f;
        try {
            renderFrame();
        } catch (...) {
        }
    }

    std::string err;
    if (!engine_->openResource(resource, &err)) {
        kit2d::logError(("MovieBlast openResource failed for '" + resource.uriString() + "': " + err).c_str());
        screen_ = AppScreen::Browser;
        statusBanner_ = "PLAYBACK ERROR: " + err;
        statusBannerTimer_ = 4.5f;
        return false;
    }
    statusBanner_.clear();
    statusBannerTimer_ = 0.0f;

    // Internal/embedded subtitles start disabled by default unless restored from per-movie prefs.
    engine_->setEmbeddedSubtitleTrack(-1);

    activeVideo_ = resource;
    activeDirectUrl_.clear();
    activeMediaKey_ = resource.uriString();
    activeVideoTitle_ = resource.displayName();
    activeVideoProtocol_ = resource.uri().protocol();

    const std::int64_t initialDur = engine_->durationMs();
    std::int64_t resumePos = 0;
    if (auto saved = config_->resumePositionMs(resource.uriString()); !fromBeginning && saved.has_value()) {
        resumePos = *saved;
        if (initialDur <= 0 || resumePos < initialDur - 15000) {
            engine_->seekToMs(resumePos);
        } else {
            resumePos = 0;
        }
    }

    seek_.reset(initialDur, resumePos);
    if (thumbnails_) {
        thumbnails_->openForMedia(resource, initialDur, core::SegmentSeekController::kDefaultSegmentMs);
        thumbnailRequestPending_ = true;
    }

    const auto savedPrefs = config_->moviePrefs(resource.uriString());
    if (savedPrefs.has_value() && savedPrefs->subtitleEncoding.has_value()) {
        selectedSubEncoding_ = subtitles::encodingFromKey(*savedPrefs->subtitleEncoding);
    }
    if (savedPrefs.has_value() && savedPrefs->audioTrackId.has_value()) {
        pendingSavedAudioTrackId_ = *savedPrefs->audioTrackId;
    }

    const auto exactSidecarUri = discoverSidecarSubtitles(resource);

    const bool hasSavedSubChoice = savedPrefs.has_value() &&
        (savedPrefs->showSubtitles.has_value() ||
         savedPrefs->subtitleKind != core::SavedSubtitleKind::Unset);

    if (hasSavedSubChoice) {
        const bool wantShow = savedPrefs->showSubtitles.value_or(true);
        if (savedPrefs->subtitleKind == core::SavedSubtitleKind::External &&
            !savedPrefs->externalSubtitleUri.empty()) {
            bool loaded = false;
            if (auto subRes = fileSystem_.resolve(savedPrefs->externalSubtitleUri); subRes.ok()) {
                loaded = loadExternalSubtitleResource(
                    *subRes,
                    selectedSubEncoding_,
                    /*enableDisplay=*/wantShow,
                    /*persistChoice=*/false
                );
            }
            if (!loaded && exactSidecarUri.has_value()) {
                if (auto subRes = fileSystem_.resolve(*exactSidecarUri); subRes.ok()) {
                    (void)loadExternalSubtitleResource(
                        *subRes,
                        selectedSubEncoding_,
                        /*enableDisplay=*/wantShow,
                        /*persistChoice=*/false
                    );
                }
            }
            if (!loaded && !exactSidecarUri.has_value()) {
                showSubtitles_ = false;
            }
        } else if (savedPrefs->subtitleKind == core::SavedSubtitleKind::Embedded &&
                   savedPrefs->embeddedSubtitleTrackId >= 0) {
            selectedEmbeddedSubTrackId_ = savedPrefs->embeddedSubtitleTrackId;
            showSubtitles_ = wantShow;
            if (wantShow) {
                pendingSavedEmbeddedSubTrackId_ = selectedEmbeddedSubTrackId_;
            } else {
                engine_->setEmbeddedSubtitleTrack(-1);
            }
        } else {
            showSubtitles_ = wantShow;
            if (exactSidecarUri.has_value()) {
                if (auto subRes = fileSystem_.resolve(*exactSidecarUri); subRes.ok()) {
                    (void)loadExternalSubtitleResource(
                        *subRes,
                        selectedSubEncoding_,
                        /*enableDisplay=*/wantShow,
                        /*persistChoice=*/false
                    );
                }
            } else {
                engine_->setEmbeddedSubtitleTrack(-1);
            }
        }
    } else if (exactSidecarUri.has_value()) {
        // Default rule: ALWAYS enable & load subtitles when an external subtitle file is present!
        if (auto subRes = fileSystem_.resolve(*exactSidecarUri); subRes.ok()) {
            (void)loadExternalSubtitleResource(
                *subRes,
                selectedSubEncoding_,
                /*enableDisplay=*/true,
                /*persistChoice=*/false
            );
        }
    } else {
        // Default rule: internal/embedded subtitle streams stay OFF until manually enabled by user!
        showSubtitles_ = false;
        engine_->setEmbeddedSubtitleTrack(-1);
    }

    applyPendingMediaTracks();
    rebuildSubtitleChoices();

    overlay_ = PlayerOverlay::None;
    hudVisibleTimer_ = 3.5f;
    screen_ = AppScreen::Player;
    return true;
}

bool MovieBlastApp::openDirectStreamUrl(
    const std::string& streamUrl,
    const std::string& displayTitle,
    const std::string& canonicalMediaKey,
    kitfs::Protocol badgeProtocol
) {
    if (!engine_ || streamUrl.empty()) {
        return false;
    }

    pauseAfterReopen_ = false;
    pendingStreamFallback_.reset();
    cecScrubbing_ = false;
    cecPressedMask_ = 0;
    cecStepper_.reset();
    const auto prefs = config_->moviePrefs(canonicalMediaKey.empty() ? streamUrl : canonicalMediaKey);
    selectedPlaybackMode_ = prefs && prefs->playbackMode ? *prefs->playbackMode : core::PlaybackMode::Auto;
    engine_->setPlaybackMode(selectedPlaybackMode_);
    seekGate_.releaseAll();
    pendingTapTimer_ = 0.0f;
    pendingTapZone_ = 0;
    if (thumbnails_) {
        thumbnails_->stop();
    }
    platform_.clearVideoFrame();
    platform_.clearThumbnail();
    platform_.clearSubtitle();
    lastVideoFrameIndex_ = 0;
    lastRenderedSubtitleText_.clear();
    activeExtSub_.reset();
    selectedEmbeddedSubTrackId_ = -1;
    pendingSavedAudioTrackId_.reset();
    pendingSavedEmbeddedSubTrackId_.reset();
    showSubtitles_ = false;
    discoveredSidecars_.clear();

    selectedSubEncoding_ = subtitles::encodingFromKey(
        options_.initialSubtitleEncoding.empty()
            ? config_->defaultSubtitleEncoding()
            : options_.initialSubtitleEncoding
    );

    std::string err;
    if (!engine_->openDirectUrl(streamUrl, &err)) {
        statusBanner_ = "STREAM ERROR: " + err;
        statusBannerTimer_ = 4.5f;
        return false;
    }

    engine_->setEmbeddedSubtitleTrack(-1);

    activeVideo_ = {};
    activeDirectUrl_ = streamUrl;
    activeMediaKey_ = !canonicalMediaKey.empty() ? canonicalMediaKey : streamUrl;
    activeVideoTitle_ = !displayTitle.empty() ? displayTitle : "Stream";
    activeVideoProtocol_ = badgeProtocol;

    const std::int64_t initialDur = engine_->durationMs();
    std::int64_t resumePos = 0;
    if (auto saved = config_->resumePositionMs(activeMediaKey_); saved.has_value()) {
        resumePos = *saved;
        if (initialDur <= 0 || resumePos < initialDur - 15000) {
            engine_->seekToMs(resumePos);
        } else {
            resumePos = 0;
        }
    }

    seek_.reset(initialDur, resumePos);
    if (thumbnails_) {
        thumbnails_->openForDirectUrl(
            streamUrl,
            activeMediaKey_,
            initialDur,
            core::SegmentSeekController::kDefaultSegmentMs
        );
        thumbnailRequestPending_ = true;
    }

    const auto savedPrefs = config_->moviePrefs(activeMediaKey_);
    if (savedPrefs.has_value() && savedPrefs->subtitleEncoding.has_value()) {
        selectedSubEncoding_ = subtitles::encodingFromKey(*savedPrefs->subtitleEncoding);
    }
    if (savedPrefs.has_value() && savedPrefs->audioTrackId.has_value()) {
        pendingSavedAudioTrackId_ = *savedPrefs->audioTrackId;
    }
    if (savedPrefs.has_value() && savedPrefs->subtitleKind == core::SavedSubtitleKind::Embedded &&
        savedPrefs->embeddedSubtitleTrackId >= 0) {
        const bool wantShow = savedPrefs->showSubtitles.value_or(true);
        selectedEmbeddedSubTrackId_ = savedPrefs->embeddedSubtitleTrackId;
        showSubtitles_ = wantShow;
        if (wantShow) {
            pendingSavedEmbeddedSubTrackId_ = selectedEmbeddedSubTrackId_;
        }
    } else {
        showSubtitles_ = false;
    }

    applyPendingMediaTracks();
    rebuildSubtitleChoices();

    statusBanner_.clear();
    statusBannerTimer_ = 0.0f;
    overlay_ = PlayerOverlay::None;
    hudVisibleTimer_ = 3.5f;
    screen_ = AppScreen::Player;
    return true;
}

bool MovieBlastApp::applyLaunchHandoff(const core::LaunchHandoffRequest& request) {
    if (!request.valid()) {
        return false;
    }

    kit2d::logInfo("MovieBlast applying playback handoff");

    if (!request.filenameEncoding.empty()) {
        const auto enc = kitfs::textEncodingFromKey(request.filenameEncoding);
        selectedFsEncoding_ = enc;
        fileSystem_.setFallbackFilenameEncoding(enc);
    }

    kitfs::Protocol fallbackBadge = kitfs::Protocol::WebDav;
    std::string fallbackTitle = request.displayTitle;

    if (!request.mediaUri.empty()) {
        auto resolved = fileSystem_.resolve(request.mediaUri);
        if (resolved.ok()) {
            fallbackBadge = resolved->uri().protocol();
            if (fallbackTitle.empty()) {
                fallbackTitle = resolved->displayName();
            }
            if (resolved->uri().isRemote() && request.hasCredentials) {
                kitfs::Credentials creds;
                creds.username = request.credUsername;
                creds.password = request.credPassword;
                creds.domain = request.credDomain;
                creds.anonymous = request.credUsername.empty() && request.credPassword.empty();
                fileSystem_.credentials().setForUri(
                    resolved->uri(),
                    std::move(creds),
                    request.saveCredentials
                );
                fileSystem_.disconnect(resolved->uri());
            }

            if (openVideoResource(*resolved)) {
                if (!request.fallbackStreamUrl.empty()) {
                    pendingStreamFallback_ = StreamFallback { request.fallbackStreamUrl, fallbackTitle,
                        resolved->uriString(), request.subtitleUri, fallbackBadge };
                }
                if (!request.displayTitle.empty()) {
                    activeVideoTitle_ = request.displayTitle;
                }
                if (!request.subtitleUri.empty()) {
                    if (auto subRes = fileSystem_.resolve(request.subtitleUri); subRes.ok()) {
                        (void)loadExternalSubtitleResource(*subRes, selectedSubEncoding_);
                    }
                }
                return true;
            }
        } else {
            statusBanner_ = "OPEN ERROR: " + resolved.error().message;
            statusBannerTimer_ = 4.0f;
        }
    }

    if (!request.fallbackStreamUrl.empty()) {
        if (fallbackTitle.empty()) {
            const std::string& src = !request.mediaUri.empty() ? request.mediaUri : request.fallbackStreamUrl;
            const auto slash = src.rfind('/');
            fallbackTitle = (slash != std::string::npos && slash + 1 < src.size())
                ? src.substr(slash + 1)
                : src;
        }
        if (openDirectStreamUrl(request.fallbackStreamUrl, fallbackTitle, request.mediaUri, fallbackBadge)) {
            if (!request.subtitleUri.empty()) {
                if (auto subRes = fileSystem_.resolve(request.subtitleUri); subRes.ok()) {
                    (void)loadExternalSubtitleResource(*subRes, selectedSubEncoding_);
                }
            }
            return true;
        }
    }

    return false;
}

std::optional<std::string> MovieBlastApp::discoverSidecarSubtitles(const kitfs::Resource& videoResource) {
    discoveredSidecars_.clear();
    const std::string videoName = videoResource.displayName();
    const auto dot = videoName.rfind('.');
    const std::string stemLower = toLowerCopy(
        dot == std::string::npos ? std::string_view(videoName) : std::string_view(videoName).substr(0, dot)
    );

    auto listRes = videoResource.parent().list();
    if (!listRes) {
        return std::nullopt;
    }

    std::vector<std::pair<std::string, std::string>> matching;
    std::vector<std::pair<std::string, std::string>> others;
    for (const auto& entry : *listRes) {
        if (!entry.isFile() || entry.hidden ||
            (!entry.name.empty() && entry.name.front() == '.') ||
            !subtitles::isSupportedSubtitleFilename(entry.name)) {
            continue;
        }
        const std::string lower = toLowerCopy(entry.name);
        if (!stemLower.empty() && lower.rfind(stemLower, 0) == 0) {
            matching.emplace_back(entry.name, entry.uri);
        } else {
            others.emplace_back(entry.name, entry.uri);
        }
    }

    discoveredSidecars_ = matching;
    for (auto& o : others) {
        discoveredSidecars_.push_back(std::move(o));
    }

    if (!matching.empty()) {
        return matching.front().second;
    }
    return std::nullopt;
}

void MovieBlastApp::applyPendingMediaTracks() {
    if (!engine_) return;

    if (pendingSavedAudioTrackId_.has_value()) {
        const int targetAudio = *pendingSavedAudioTrackId_;
        const auto tracks = engine_->audioTracks();
        bool found = false;
        for (const auto& tr : tracks) {
            if (tr.id == targetAudio) {
                found = true;
                break;
            }
        }
        if (found || (targetAudio < 0 && !tracks.empty())) {
            engine_->setAudioTrack(targetAudio);
            pendingSavedAudioTrackId_.reset();
        }
    }

    // Keep LibVLC's internal subtitle stream suppressed whenever subtitles are OFF or an external
    // subtitle file is active (prevents MKV default/forced internal tracks from turning on by themselves).
    if (!showSubtitles_ || activeExtSub_.has_value()) {
        if (engine_->currentEmbeddedSubtitleTrack() >= 0) {
            engine_->setEmbeddedSubtitleTrack(-1);
        }
    } else if (pendingSavedEmbeddedSubTrackId_.has_value()) {
        const int targetSub = *pendingSavedEmbeddedSubTrackId_;
        const auto tracks = engine_->embeddedSubtitleTracks();
        for (const auto& tr : tracks) {
            if (tr.id == targetSub) {
                engine_->setEmbeddedSubtitleTrack(targetSub);
                pendingSavedEmbeddedSubTrackId_.reset();
                break;
            }
        }
    }
}

void MovieBlastApp::saveActiveMoviePrefs(
    std::optional<int> audioTrackOverride,
    std::optional<bool> showSubsOverride,
    std::optional<core::SavedSubtitleKind> subKindOverride,
    std::optional<std::string> extSubUriOverride,
    std::optional<int> embSubIdOverride,
    std::optional<std::string> encodingOverride
) {
    if (!config_ || activeMediaKey_.empty()) return;
    core::MovieMediaPrefs prefs = config_->moviePrefs(activeMediaKey_).value_or(core::MovieMediaPrefs {});

    if (audioTrackOverride.has_value()) {
        prefs.audioTrackId = *audioTrackOverride;
    }
    if (showSubsOverride.has_value()) {
        prefs.showSubtitles = *showSubsOverride;
    }
    if (subKindOverride.has_value()) {
        prefs.subtitleKind = *subKindOverride;
    }
    if (extSubUriOverride.has_value()) {
        prefs.externalSubtitleUri = *extSubUriOverride;
    }
    if (embSubIdOverride.has_value()) {
        prefs.embeddedSubtitleTrackId = *embSubIdOverride;
    }
    if (encodingOverride.has_value()) {
        prefs.subtitleEncoding = *encodingOverride;
    }

    config_->setMoviePrefs(activeMediaKey_, std::move(prefs));
    config_->save();
}

bool MovieBlastApp::loadExternalSubtitleResource(
    kitfs::Resource resource,
    std::optional<subtitles::SubtitleEncoding> encodingOverride,
    bool enableDisplay,
    bool persistChoice
) {
    auto bytesRes = resource.readAll(16ULL * 1024 * 1024);
    if (!bytesRes) {
        statusBanner_ = "SUBTITLE READ ERROR: " + bytesRes.error().message;
        statusBannerTimer_ = 3.5f;
        return false;
    }

    const auto enc = encodingOverride.value_or(selectedSubEncoding_);
    const double fps = engine_ ? engine_->videoFps() : 23.976;
    const std::string displaySubName = resource.displayName();
    auto track = subtitles::parseSubtitleBytes(
        *bytesRes,
        displaySubName,
        resource.uriString(),
        enc,
        fps,
        subtitles::SubtitleEncoding::Cp1253
    );

    if (track.empty()) {
        statusBanner_ = "NO VALID SUBTITLE CUES FOUND IN " + displaySubName;
        statusBannerTimer_ = 3.5f;
        return false;
    }

    // Disable LibVLC's embedded SPU when our external Unicode subtitle renderer is active.
    if (engine_) {
        engine_->setEmbeddedSubtitleTrack(-1);
    }

    selectedEmbeddedSubTrackId_ = -1;
    pendingSavedEmbeddedSubTrackId_.reset();
    showSubtitles_ = enableDisplay;
    activeExtSub_ = std::move(track);
    lastRenderedSubtitleText_.clear();
    updateActiveSubtitleTexture();
    rebuildSubtitleChoices();

    if (persistChoice) {
        saveActiveMoviePrefs(
            std::nullopt,
            enableDisplay,
            core::SavedSubtitleKind::External,
            activeExtSub_->sourceUri,
            -1,
            std::nullopt
        );
    }

    if (enableDisplay) {
        statusBanner_ = "SUBTITLE: " + activeExtSub_->label + " [" +
            subtitles::encodingDisplayName(activeExtSub_->resolvedEncoding) + "]";
        statusBannerTimer_ = 3.0f;
    }
    return true;
}

void MovieBlastApp::setSubtitleEncoding(subtitles::SubtitleEncoding encoding) {
    selectedSubEncoding_ = encoding;
    if (!activeMediaKey_.empty()) {
        saveActiveMoviePrefs(
            std::nullopt,
            std::nullopt,
            std::nullopt,
            std::nullopt,
            std::nullopt,
            std::string(subtitles::encodingKey(encoding))
        );
    } else if (config_) {
        config_->setDefaultSubtitleEncoding(subtitles::encodingKey(encoding));
        config_->save();
    }

    if (activeExtSub_.has_value()) {
        activeExtSub_->reloadWithEncoding(encoding, subtitles::SubtitleEncoding::Cp1253);
        lastRenderedSubtitleText_.clear();
        updateActiveSubtitleTexture();
        statusBanner_ = "SUBTITLE LOCALE: " + std::string(subtitles::encodingDisplayName(activeExtSub_->resolvedEncoding));
        statusBannerTimer_ = 2.5f;
    }
}

void MovieBlastApp::setShowSubtitles(bool show) {
    showSubtitles_ = show;
    if (!showSubtitles_) {
        pendingSavedEmbeddedSubTrackId_.reset();
        lastRenderedSubtitleText_.clear();
        platform_.clearSubtitle();
        if (engine_) {
            const int curEmb = engine_->currentEmbeddedSubtitleTrack();
            if (curEmb >= 0 && selectedEmbeddedSubTrackId_ < 0) {
                selectedEmbeddedSubTrackId_ = curEmb;
            }
            engine_->setEmbeddedSubtitleTrack(-1);
        }
        if (activeExtSub_.has_value()) {
            saveActiveMoviePrefs(
                std::nullopt,
                false,
                core::SavedSubtitleKind::External,
                activeExtSub_->sourceUri,
                -1,
                std::nullopt
            );
        } else if (selectedEmbeddedSubTrackId_ >= 0) {
            saveActiveMoviePrefs(
                std::nullopt,
                false,
                core::SavedSubtitleKind::Embedded,
                std::string {},
                selectedEmbeddedSubTrackId_,
                std::nullopt
            );
        } else {
            saveActiveMoviePrefs(std::nullopt, false, std::nullopt, std::nullopt, std::nullopt, std::nullopt);
        }
        statusBanner_ = "SUBTITLES: OFF";
        statusBannerTimer_ = 2.0f;
        return;
    }

    // Turning subtitles ON: restore active external subtitle, or saved embedded track, or pick first available.
    if (activeExtSub_.has_value()) {
        if (engine_) engine_->setEmbeddedSubtitleTrack(-1);
        lastRenderedSubtitleText_.clear();
        updateActiveSubtitleTexture();
        saveActiveMoviePrefs(
            std::nullopt,
            true,
            core::SavedSubtitleKind::External,
            activeExtSub_->sourceUri,
            -1,
            std::nullopt
        );
        statusBanner_ = "SUBTITLES: ON (" + activeExtSub_->label + ")";
        statusBannerTimer_ = 2.0f;
        return;
    }
    if (selectedEmbeddedSubTrackId_ >= 0 && engine_) {
        engine_->setEmbeddedSubtitleTrack(selectedEmbeddedSubTrackId_);
        saveActiveMoviePrefs(
            std::nullopt,
            true,
            core::SavedSubtitleKind::Embedded,
            std::string {},
            selectedEmbeddedSubTrackId_,
            std::nullopt
        );
        statusBanner_ = "SUBTITLES: ON";
        statusBannerTimer_ = 2.0f;
        return;
    }

    rebuildSubtitleChoices();
    for (const auto& c : subtitleChoices_) {
        if (c.kind == SubtitleChoice::Kind::ExternalSidecar) {
            if (auto res = fileSystem_.resolve(c.uri); res.ok() &&
                loadExternalSubtitleResource(*res, selectedSubEncoding_, true, true)) {
                return;
            }
        } else if (c.kind == SubtitleChoice::Kind::EmbeddedTrack && engine_) {
            selectedEmbeddedSubTrackId_ = c.embeddedTrackId;
            engine_->setEmbeddedSubtitleTrack(c.embeddedTrackId);
            saveActiveMoviePrefs(
                std::nullopt,
                true,
                core::SavedSubtitleKind::Embedded,
                std::string {},
                c.embeddedTrackId,
                std::nullopt
            );
            statusBanner_ = "SUBTITLES: ON (" + c.label + ")";
            statusBannerTimer_ = 2.0f;
            return;
        }
    }
    saveActiveMoviePrefs(std::nullopt, true, std::nullopt, std::nullopt, std::nullopt, std::nullopt);
    statusBanner_ = "SUBTITLES: ON (NONE LOADED)";
    statusBannerTimer_ = 2.0f;
}

void MovieBlastApp::setFilenameEncoding(kitfs::TextEncoding encoding) {
    selectedFsEncoding_ = encoding;
    fileSystem_.setFallbackFilenameEncoding(encoding);
    if (config_) {
        config_->setDefaultFilenameEncoding(std::string(kitfs::textEncodingKey(encoding)));
        config_->save();
    }
    if (browserView_) {
        auto& ctrl = browserView_->controller();
        if (!ctrl.isAtSourcesRoot() && ctrl.currentDirectory().isValid() && !ctrl.isBusy()) {
            ctrl.refresh();
        }
    }
    statusBanner_ = "FILENAME ENCODING: " + std::string(kitfs::textEncodingDisplayName(encoding));
    statusBannerTimer_ = 2.8f;
}

void MovieBlastApp::cycleFilenameEncoding(int delta) {
    const auto& encs = kitfs::supportedTextEncodings();
    int idx = 0;
    for (int i = 0; i < static_cast<int>(encs.size()); ++i) {
        if (encs[static_cast<std::size_t>(i)].encoding == selectedFsEncoding_) {
            idx = i;
            break;
        }
    }
    const int next = (idx + delta + static_cast<int>(encs.size())) % static_cast<int>(encs.size());
    setFilenameEncoding(encs[static_cast<std::size_t>(next)].encoding);
}

void MovieBlastApp::setPlaybackMode(core::PlaybackMode mode) {
    if (!engine_ || activeMediaKey_.empty() || selectedPlaybackMode_ == mode) return;
    const auto previousMode = selectedPlaybackMode_;
    const auto position = std::max<std::int64_t>(0, engine_->currentTimeMs());
    const bool paused = engine_->state() == media::PlaybackState::Paused;
    const int audioTrack = engine_->currentAudioTrack();
    seekGate_.releaseAll();
    seek_.cancelScrub();
    thumbnailRequestPending_ = false;
    cecScrubbing_ = false;
    cecPressedMask_ = 0;
    cecStepper_.reset();
    if (thumbnails_) thumbnails_->stop();

    auto reopen = [&]() {
        std::string err;
        const bool ok = activeVideo_.valid()
            ? engine_->openResource(activeVideo_, &err)
            : engine_->openDirectUrl(activeDirectUrl_, &err);
        if (!ok) statusBanner_ = "PLAYBACK ERROR: " + err;
        return ok;
    };
    engine_->setPlaybackMode(mode);
    if (!reopen()) {
        engine_->setPlaybackMode(previousMode);
        if (!reopen()) {
            statusBannerTimer_ = 5.0f;
            return;
        }
        mode = previousMode;
    }
    selectedPlaybackMode_ = mode;
    engine_->seekToMs(position);
    pauseAfterReopen_ = paused;
    if (paused && engine_->state() == media::PlaybackState::Playing) {
        engine_->pause();
        pauseAfterReopen_ = false;
    }
    pendingSavedAudioTrackId_ = audioTrack;
    if (showSubtitles_ && !activeExtSub_ && selectedEmbeddedSubTrackId_ >= 0) {
        pendingSavedEmbeddedSubTrackId_ = selectedEmbeddedSubTrackId_;
    }
    applyPendingMediaTracks();
    platform_.clearVideoFrame();
    platform_.clearThumbnail();
    lastVideoFrameIndex_ = 0;
    seek_.reset(engine_->durationMs(), position);
    if (thumbnails_) {
        if (activeVideo_.valid()) {
            thumbnails_->openForMedia(activeVideo_, engine_->durationMs());
        } else {
            thumbnails_->openForDirectUrl(activeDirectUrl_, activeMediaKey_, engine_->durationMs());
        }
        thumbnailRequestPending_ = true;
    }
    auto prefs = config_->moviePrefs(activeMediaKey_).value_or(core::MovieMediaPrefs {});
    prefs.playbackMode = mode;
    config_->setMoviePrefs(activeMediaKey_, std::move(prefs));
    config_->save();
    statusBanner_ = "PLAYBACK MODE: " + std::string(core::playbackModeDisplayName(mode));
    statusBannerTimer_ = 3.0f;
}

void MovieBlastApp::cyclePlaybackMode(int delta) {
    const int next = (static_cast<int>(selectedPlaybackMode_) + delta + 3) % 3;
    setPlaybackMode(static_cast<core::PlaybackMode>(next));
}

void MovieBlastApp::setRemoteSeekMode(core::RemoteSeekMode mode) {
    if (!config_) return;
    seekGate_.releaseAll();
    seek_.cancelScrub();
    thumbnailRequestPending_ = false;
    cecScrubbing_ = false;
    cecPressedMask_ = 0;
    cecStepper_.reset();
    config_->setRemoteSeekMode(mode);
    platform_.setRemoteSeekMode(mode);
    config_->save();
    statusBanner_ = "REMOTE SEEK: " + std::string(core::remoteSeekModeDisplayName(mode));
    statusBannerTimer_ = 3.0f;
}

void MovieBlastApp::cycleRemoteSeekMode(int delta) {
    const int next = (static_cast<int>(config_->remoteSeekMode()) + delta + 3) % 3;
    setRemoteSeekMode(static_cast<core::RemoteSeekMode>(next));
}

void MovieBlastApp::cycleSubtitleEncoding(int delta) {
    const auto& encs = subtitles::supportedEncodings();
    int idx = 0;
    for (int i = 0; i < static_cast<int>(encs.size()); ++i) {
        if (encs[static_cast<std::size_t>(i)].encoding == selectedSubEncoding_) {
            idx = i;
            break;
        }
    }
    const int next = (idx + delta + static_cast<int>(encs.size())) % static_cast<int>(encs.size());
    setSubtitleEncoding(encs[static_cast<std::size_t>(next)].encoding);
}

std::vector<media::MediaTrackInfo> MovieBlastApp::selectableAudioTracks() const {
    std::vector<media::MediaTrackInfo> ordered;
    if (!engine_) return ordered;
    const auto raw = engine_->audioTracks();
    std::vector<media::MediaTrackInfo> disabled;
    for (const auto& tr : raw) {
        if (tr.id >= 0) {
            ordered.push_back(tr);
        } else {
            disabled.push_back({ tr.id, "Audio Off / Muted" });
        }
    }
    for (auto& d : disabled) {
        ordered.push_back(std::move(d));
    }
    return ordered;
}

std::string MovieBlastApp::activeSubtitleSummary() const {
    if (activeExtSub_.has_value()) {
        return activeExtSub_->label;
    }
    if (engine_) {
        const int curId = showSubtitles_
            ? engine_->currentEmbeddedSubtitleTrack()
            : selectedEmbeddedSubTrackId_;
        if (curId >= 0) {
            for (const auto& t : engine_->embeddedSubtitleTracks()) {
                if (t.id == curId) return t.name;
            }
            return "Embedded #" + std::to_string(curId);
        }
    }
    return "None";
}

std::string MovieBlastApp::activeAudioSummary() const {
    if (!engine_) return "Default";
    const int curId = engine_->currentAudioTrack();
    for (const auto& t : selectableAudioTracks()) {
        if (t.id == curId) return t.name;
    }
    return curId < 0 ? "Audio Off / Muted" : ("Track " + std::to_string(curId));
}

void MovieBlastApp::rebuildSubtitleChoices() {
    subtitleChoices_.clear();

    for (const auto& [name, uri] : discoveredSidecars_) {
        subtitleChoices_.push_back({ SubtitleChoice::Kind::ExternalSidecar, name, uri, -1 });
    }
    if (activeExtSub_.has_value()) {
        bool alreadyListed = false;
        for (const auto& c : subtitleChoices_) {
            if (c.kind == SubtitleChoice::Kind::ExternalSidecar && c.uri == activeExtSub_->sourceUri) {
                alreadyListed = true;
                break;
            }
        }
        if (!alreadyListed) {
            subtitleChoices_.push_back({
                SubtitleChoice::Kind::ExternalSidecar,
                activeExtSub_->label,
                activeExtSub_->sourceUri,
                -1
            });
        }
    }
    if (engine_) {
        for (const auto& emb : engine_->embeddedSubtitleTracks()) {
            if (emb.id >= 0) {
                subtitleChoices_.push_back({
                    SubtitleChoice::Kind::EmbeddedTrack,
                    "[EMBEDDED] " + emb.name,
                    {},
                    emb.id
                });
            }
        }
    }
    subtitleChoices_.push_back({
        SubtitleChoice::Kind::BrowseFile,
        "+ BROWSE FOR .SRT / .SUB FILE (KITFS)...",
        {},
        -1
    });
}

void MovieBlastApp::closeActiveVideoToBrowser() {
    pendingStreamFallback_.reset();
    cecScrubbing_ = false;
    cecPressedMask_ = 0;
    cecStepper_.reset();
    pauseAfterReopen_ = false;
    seekGate_.releaseAll();
    pendingTapTimer_ = 0.0f;
    pendingTapZone_ = 0;
    if (thumbnails_) {
        thumbnails_->stop();
    }
    if (engine_ && !activeMediaKey_.empty()) {
        const std::int64_t pos = engine_->currentTimeMs();
        const std::int64_t dur = engine_->durationMs();
        if (dur > 0 && pos > 10000 && pos < dur - 15000) {
            config_->setResumePositionMs(activeMediaKey_, pos);
        } else if (dur > 0 && pos >= dur - 15000) {
            config_->clearResumePosition(activeMediaKey_);
        }
        config_->save();
    }
    if (engine_) {
        engine_->close();
    }
    activeVideo_ = {};
    activeMediaKey_.clear();
    activeDirectUrl_.clear();
    platform_.clearVideoFrame();
    platform_.clearThumbnail();
    platform_.clearSubtitle();
    activeExtSub_.reset();
    selectedEmbeddedSubTrackId_ = -1;
    pendingSavedAudioTrackId_.reset();
    pendingSavedEmbeddedSubTrackId_.reset();
    showSubtitles_ = false;
    lastRenderedSubtitleText_.clear();
    overlay_ = PlayerOverlay::None;
    openBrowser(BrowserModeKind::PickVideo);
}

void MovieBlastApp::openAddSourceModal() {
    addSourceModal_ = {};
    addSourceModal_.open = true;
    addSourceModal_.protocolIndex = 0; // SMB default
    addSourceModal_.focusedField = AddSourceModalState::Field::Location;
    statusBanner_.clear();
}

std::vector<MovieBlastApp::AddSourceModalState::Field> MovieBlastApp::visibleAddSourceFields() const {
    const auto& proto = kSourceProtos[static_cast<std::size_t>(addSourceModal_.protocolIndex)];
    std::vector<AddSourceModalState::Field> fields {
        AddSourceModalState::Field::Protocol,
        AddSourceModalState::Field::Label,
        AddSourceModalState::Field::Location,
    };
    if (proto.isRemote) {
        fields.push_back(AddSourceModalState::Field::Username);
        fields.push_back(AddSourceModalState::Field::Password);
        if (proto.isSmb) {
            fields.push_back(AddSourceModalState::Field::Domain);
        }
        fields.push_back(AddSourceModalState::Field::SaveCredentials);
        fields.push_back(AddSourceModalState::Field::FilenameEncoding);
    }
    fields.push_back(AddSourceModalState::Field::Submit);
    fields.push_back(AddSourceModalState::Field::Cancel);
    return fields;
}

std::string* MovieBlastApp::activeAddSourceTextBuffer() {
    if (!addSourceModal_.open) return nullptr;
    switch (addSourceModal_.focusedField) {
    case AddSourceModalState::Field::Label: return &addSourceModal_.label;
    case AddSourceModalState::Field::Location: return &addSourceModal_.location;
    case AddSourceModalState::Field::Username: return &addSourceModal_.username;
    case AddSourceModalState::Field::Password: return &addSourceModal_.password;
    case AddSourceModalState::Field::Domain: return &addSourceModal_.domain;
    default: return nullptr;
    }
}

void MovieBlastApp::dispatchTextChar(char ch) {
    if (ch < 32 || ch > 126) return;
    if (screen_ == AppScreen::Browser && addSourceModal_.open) {
        if (auto* buf = activeAddSourceTextBuffer()) buf->push_back(ch);
    } else if (screen_ == AppScreen::Browser && browserView_) {
        browserView_->controller().handleTextInput(ch);
    }
}

void MovieBlastApp::dispatchBackspace() {
    if (screen_ == AppScreen::Browser && addSourceModal_.open) {
        if (auto* buf = activeAddSourceTextBuffer(); buf && !buf->empty()) buf->pop_back();
    } else if (screen_ == AppScreen::Browser && browserView_) {
        browserView_->controller().handleTextBackspace();
    }
}

void MovieBlastApp::handleAddSourceOskCommand(platform::UiCommand cmd) {
    const auto& rows = kitfs::ui::BrowserController::oskRows(addSourceModal_.oskUpper);
    const int totalRows = static_cast<int>(rows.size()) + 1;
    auto rowLen = [&](int r) -> int {
        return r < static_cast<int>(rows.size())
            ? static_cast<int>(rows[static_cast<std::size_t>(r)].size())
            : 4;
    };

    switch (cmd) {
    case platform::UiCommand::Up:
        addSourceModal_.oskRow = (addSourceModal_.oskRow + totalRows - 1) % totalRows;
        addSourceModal_.oskCol = std::min(addSourceModal_.oskCol, rowLen(addSourceModal_.oskRow) - 1);
        break;
    case platform::UiCommand::Down:
        addSourceModal_.oskRow = (addSourceModal_.oskRow + 1) % totalRows;
        addSourceModal_.oskCol = std::min(addSourceModal_.oskCol, rowLen(addSourceModal_.oskRow) - 1);
        break;
    case platform::UiCommand::Left: {
        const int len = rowLen(addSourceModal_.oskRow);
        addSourceModal_.oskCol = (addSourceModal_.oskCol + len - 1) % len;
        break;
    }
    case platform::UiCommand::Right: {
        const int len = rowLen(addSourceModal_.oskRow);
        addSourceModal_.oskCol = (addSourceModal_.oskCol + 1) % len;
        break;
    }
    case platform::UiCommand::Back:
        addSourceModal_.oskOpen = false;
        break;
    case platform::UiCommand::Confirm:
        if (addSourceModal_.oskRow < static_cast<int>(rows.size())) {
            dispatchTextChar(rows[static_cast<std::size_t>(addSourceModal_.oskRow)]
                                 [static_cast<std::size_t>(addSourceModal_.oskCol)]);
        } else {
            switch (addSourceModal_.oskCol) {
            case 0: addSourceModal_.oskUpper = !addSourceModal_.oskUpper; break;
            case 1: dispatchTextChar(' '); break;
            case 2: dispatchBackspace(); break;
            case 3: addSourceModal_.oskOpen = false; break;
            default: break;
            }
        }
        break;
    default:
        break;
    }
}

void MovieBlastApp::submitAddSourceModal() {
    const auto& proto = kSourceProtos[static_cast<std::size_t>(addSourceModal_.protocolIndex)];
    std::string rawLoc = trimCopy(addSourceModal_.location);
    if (rawLoc.empty()) {
        statusBanner_ = "ENTER A SERVER HOST/SHARE OR PATH";
        statusBannerTimer_ = 3.0f;
        return;
    }

    if (proto.isRemote) {
        std::replace(rawLoc.begin(), rawLoc.end(), '\\', '/');
    }

    std::string fullUri = rawLoc;
    if (fullUri.find("://") == std::string::npos) {
        if (std::string_view(proto.scheme) == "file") {
            fullUri = kitfs::Uri::fromLocalPath(rawLoc).toString(false);
        } else {
            while (!rawLoc.empty() && rawLoc.front() == '/') rawLoc.erase(rawLoc.begin());
            fullUri = std::string(proto.scheme) + "://" + rawLoc;
        }
    }

    auto parsed = kitfs::Uri::parse(fullUri);
    if (!parsed || (parsed->isRemote() && parsed->host().empty())) {
        statusBanner_ = "INVALID SERVER URI";
        statusBannerTimer_ = 3.5f;
        return;
    }

    kitfs::MountConfig mount;
    const std::string cleanLabel = trimCopy(addSourceModal_.label);
    if (!cleanLabel.empty()) {
        mount.label = cleanLabel;
    } else if (!parsed->host().empty()) {
        const std::string share = parsed->smbShare();
        mount.label = std::string(proto.displayName) + " " + parsed->host() +
            (share.empty() ? "" : ("/" + share));
    } else {
        mount.label = std::string(proto.displayName) + " Storage";
    }
    mount.id = sanitizeId(mount.label);
    mount.rootUri = parsed->withoutCredentials().toString(false);
    mount.requiresCredentials = false;
    mount.readOnly = false;
    if (proto.isRemote && addSourceModal_.filenameEncodingIndex > 0) {
        const auto& encs = kitfs::supportedTextEncodings();
        const std::size_t idx = static_cast<std::size_t>(addSourceModal_.filenameEncodingIndex - 1);
        if (idx < encs.size()) {
            mount.filenameEncoding = encs[idx].encoding;
        }
    }

    const std::string user = trimCopy(addSourceModal_.username);
    const std::string domain = trimCopy(addSourceModal_.domain);
    if (!user.empty() || !addSourceModal_.password.empty() || !domain.empty()) {
        kitfs::Credentials creds;
        creds.username = user;
        creds.password = addSourceModal_.password;
        creds.domain = domain;
        creds.anonymous = false;
        fileSystem_.credentials().setForUri(*parsed, std::move(creds), addSourceModal_.saveCredentials);
    }

    std::string err;
    if (!config_->upsertMount(mount, &err)) {
        statusBanner_ = "MOUNT ERROR: " + err;
        statusBannerTimer_ = 3.5f;
        return;
    }
    config_->save();
    (void)fileSystem_.addMount(mount);

    addSourceModal_.open = false;
    addSourceModal_.oskOpen = false;
    if (browserView_) {
        browserView_->controller().openSourcesRoot();
        (void)browserView_->controller().openPath(mount.rootUri);
    }
}

void MovieBlastApp::handleAddSourceCommand(platform::UiCommand cmd) {
    if (addSourceModal_.oskOpen) {
        handleAddSourceOskCommand(cmd);
        return;
    }

    const auto order = visibleAddSourceFields();
    int curIdx = 0;
    for (int i = 0; i < static_cast<int>(order.size()); ++i) {
        if (order[static_cast<std::size_t>(i)] == addSourceModal_.focusedField) {
            curIdx = i;
            break;
        }
    }
    const int n = static_cast<int>(order.size());

    auto clampFocus = [&]() {
        const auto updated = visibleAddSourceFields();
        for (auto f : updated) {
            if (f == addSourceModal_.focusedField) return;
        }
        addSourceModal_.focusedField = AddSourceModalState::Field::Protocol;
    };

    switch (cmd) {
    case platform::UiCommand::Up:
        addSourceModal_.focusedField = order[static_cast<std::size_t>((curIdx + n - 1) % n)];
        break;
    case platform::UiCommand::Down:
        addSourceModal_.focusedField = order[static_cast<std::size_t>((curIdx + 1) % n)];
        break;
    case platform::UiCommand::Left:
        if (addSourceModal_.focusedField == AddSourceModalState::Field::Protocol) {
            const int pCount = static_cast<int>(kSourceProtos.size());
            addSourceModal_.protocolIndex = (addSourceModal_.protocolIndex + pCount - 1) % pCount;
            clampFocus();
        } else if (addSourceModal_.focusedField == AddSourceModalState::Field::SaveCredentials) {
            addSourceModal_.saveCredentials = !addSourceModal_.saveCredentials;
        } else if (addSourceModal_.focusedField == AddSourceModalState::Field::FilenameEncoding) {
            const int eCount = static_cast<int>(kitfs::supportedTextEncodings().size()) + 1;
            addSourceModal_.filenameEncodingIndex =
                (addSourceModal_.filenameEncodingIndex + eCount - 1) % eCount;
        }
        break;
    case platform::UiCommand::Right:
        if (addSourceModal_.focusedField == AddSourceModalState::Field::Protocol) {
            const int pCount = static_cast<int>(kSourceProtos.size());
            addSourceModal_.protocolIndex = (addSourceModal_.protocolIndex + 1) % pCount;
            clampFocus();
        } else if (addSourceModal_.focusedField == AddSourceModalState::Field::SaveCredentials) {
            addSourceModal_.saveCredentials = !addSourceModal_.saveCredentials;
        } else if (addSourceModal_.focusedField == AddSourceModalState::Field::FilenameEncoding) {
            const int eCount = static_cast<int>(kitfs::supportedTextEncodings().size()) + 1;
            addSourceModal_.filenameEncodingIndex =
                (addSourceModal_.filenameEncodingIndex + 1) % eCount;
        }
        break;
    case platform::UiCommand::Confirm:
        switch (addSourceModal_.focusedField) {
        case AddSourceModalState::Field::Protocol: {
            const int pCount = static_cast<int>(kSourceProtos.size());
            addSourceModal_.protocolIndex = (addSourceModal_.protocolIndex + 1) % pCount;
            clampFocus();
            break;
        }
        case AddSourceModalState::Field::SaveCredentials:
            addSourceModal_.saveCredentials = !addSourceModal_.saveCredentials;
            break;
        case AddSourceModalState::Field::FilenameEncoding: {
            const int eCount = static_cast<int>(kitfs::supportedTextEncodings().size()) + 1;
            addSourceModal_.filenameEncodingIndex =
                (addSourceModal_.filenameEncodingIndex + 1) % eCount;
            break;
        }
        case AddSourceModalState::Field::Submit:
            submitAddSourceModal();
            break;
        case AddSourceModalState::Field::Cancel:
            addSourceModal_.open = false;
            break;
        default:
            addSourceModal_.oskOpen = true;
            addSourceModal_.oskRow = 1;
            addSourceModal_.oskCol = 0;
            break;
        }
        break;
    case platform::UiCommand::Back:
        addSourceModal_.open = false;
        break;
    default:
        break;
    }
}

void MovieBlastApp::handleAddSourceTap(float wx, float wy, bool openOskOnFieldTap) {
    if (!addSourceModal_.open) return;
    const int w = logicalW_;
    const int h = logicalH_;
    const auto& proto = kSourceProtos[static_cast<std::size_t>(addSourceModal_.protocolIndex)];
    const int fieldRows = proto.isRemote ? (proto.isSmb ? 8 : 7) : 3;
    const int mw = std::min(820, w - 24);
    const int rowPitch = (w < 600) ? 40 : 44;
    const int baseH = 152 + fieldRows * rowPitch;
    const int mh = addSourceModal_.oskOpen ? (baseH + 178) : baseH;
    const int mx = (w - mw) / 2;
    const int my = std::max(12, (h - mh) / 2);
    const int labelW = (w < 600) ? 116 : 220;

    const auto fields = visibleAddSourceFields();
    int fy = my + 78;
    for (auto f : fields) {
        if (f == AddSourceModalState::Field::Submit || f == AddSourceModalState::Field::Cancel) continue;
        if (pointInRect(wx, wy, { mx + labelW, fy, mw - labelW - 18, rowPitch - 6 })) {
            addSourceModal_.focusedField = f;
            if (f == AddSourceModalState::Field::Protocol) {
                addSourceModal_.oskOpen = false;
                const int pCount = static_cast<int>(kSourceProtos.size());
                addSourceModal_.protocolIndex = (addSourceModal_.protocolIndex + 1) % pCount;
            } else if (f == AddSourceModalState::Field::SaveCredentials) {
                addSourceModal_.oskOpen = false;
                addSourceModal_.saveCredentials = !addSourceModal_.saveCredentials;
            } else if (f == AddSourceModalState::Field::FilenameEncoding) {
                addSourceModal_.oskOpen = false;
                const int eCount = static_cast<int>(kitfs::supportedTextEncodings().size()) + 1;
                addSourceModal_.filenameEncodingIndex =
                    (addSourceModal_.filenameEncodingIndex + 1) % eCount;
            } else {
                addSourceModal_.oskOpen = openOskOnFieldTap;
            }
            return;
        }
        fy += rowPitch;
    }

    const int btnY = fy + 8;
    const int btnW = (mw - 52) / 2;
    if (pointInRect(wx, wy, { mx + 18, btnY, btnW, 42 })) {
        submitAddSourceModal();
        return;
    }
    if (pointInRect(wx, wy, { mx + 34 + btnW, btnY, btnW, 42 })) {
        addSourceModal_.open = false;
        addSourceModal_.oskOpen = false;
        return;
    }

    if (addSourceModal_.oskOpen) {
        const auto& rows = kitfs::ui::BrowserController::oskRows(addSourceModal_.oskUpper);
        const int oskY = btnY + 52;
        constexpr int keyH = 28;
        constexpr int keyGap = 4;
        for (int r = 0; r < static_cast<int>(rows.size()); ++r) {
            const auto& rowStr = rows[static_cast<std::size_t>(r)];
            const int cols = static_cast<int>(rowStr.size());
            const int keyW = (mw - 36 - keyGap * (cols - 1)) / cols;
            for (int c = 0; c < cols; ++c) {
                const kit2d::Rect kr { mx + 18 + c * (keyW + keyGap), oskY + r * (keyH + keyGap), keyW, keyH };
                if (pointInRect(wx, wy, kr)) {
                    dispatchTextChar(rowStr[static_cast<std::size_t>(c)]);
                    return;
                }
            }
        }
        const int utilRow = static_cast<int>(rows.size());
        const int utilW = (mw - 36 - keyGap * 3) / 4;
        const int utilY = oskY + utilRow * (keyH + keyGap);
        for (int c = 0; c < 4; ++c) {
            const kit2d::Rect kr { mx + 18 + c * (utilW + keyGap), utilY, utilW, keyH };
            if (pointInRect(wx, wy, kr)) {
                switch (c) {
                case 0: addSourceModal_.oskUpper = !addSourceModal_.oskUpper; break;
                case 1: dispatchTextChar(' '); break;
                case 2: dispatchBackspace(); break;
                case 3: addSourceModal_.oskOpen = false; break;
                default: break;
                }
                return;
            }
        }
    }
}

void MovieBlastApp::handleAddSourcePointer(const platform::PointerEvent& ptr) {
    if (!addSourceModal_.open || !ptr.leftClick) return;
    const kit2d::Vec2 world = uiViewport_.unproject({ ptr.x, ptr.y });
    handleAddSourceTap(world.x, world.y, isPhoneLayout());
}

void MovieBlastApp::dispatchPointers(const std::vector<kit2d::PointerInput>& events) {
    for (const auto& event : events) {
        if (const auto* touch = std::get_if<kit2d::TouchEvent>(&event))
            dispatchTouch(touch->phase, touch->x, touch->y, touch->fromMouse);
        else
            dispatchPointer(std::get<kit2d::PointerEvent>(event));
    }
}

void MovieBlastApp::dispatchTouch(platform::TouchEventPhase phase, float x, float y, bool fromMouse) {
    const kit2d::Vec2 world = uiViewport_.unproject({ x, y });

    if (screen_ == AppScreen::Browser) {
        if (addSourceModal_.open) {
            if (phase == platform::TouchEventPhase::Up) {
                handleAddSourceTap(world.x, world.y, /*openOskOnFieldTap=*/!kit2d::usesSystemTextKeyboard());
            }
            return;
        }
        if (!browserView_) return;
        if (phase == platform::TouchEventPhase::Up && handleBrowserEncodingPillTap(world.x, world.y)) {
            browserView_->handleInput(kit2d::TouchEvent {kit2d::TouchPhase::Cancel});
            return;
        }
        browserView_->handleInput(kit2d::TouchEvent {phase, x, y, fromMouse}, &uiViewport_);
        return;
    }

    handlePlayerTouch(phase, world.x, world.y);
}

void MovieBlastApp::dispatchPointer(const platform::PointerEvent& ptr) {
    if (screen_ == AppScreen::Browser) {
        if (addSourceModal_.open) {
            handleAddSourcePointer(ptr);
            return;
        }
        if (!browserView_) return;
        if (handleBrowserEncodingPillClick(ptr)) return;
        browserView_->handleInput(ptr, &uiViewport_);
        return;
    }

    handlePlayerPointer(ptr);
}

void MovieBlastApp::dispatchCommand(platform::UiCommand cmd) {
    if (cmd == platform::UiCommand::ToggleFullscreen) {
        platform_.toggleFullscreen();
        return;
    }
    if (screen_ == AppScreen::Browser) {
        handleBrowserCommand(cmd);
    } else {
        handlePlayerCommand(cmd);
    }
}

void MovieBlastApp::dispatchSeekEdge(int direction, bool pressed, bool discrete) {
    if (screen_ != AppScreen::Player || overlay_ != PlayerOverlay::None) {
        return;
    }
    if (direction == 0) return;
    hudVisibleTimer_ = 3.2f;
    if (discrete) {
        const unsigned bit = direction < 0 ? 1u : 2u;
        if (!pressed) {
            cecPressedMask_ &= ~bit;
            return; // A CEC release never arms automatic seek commit.
        }
        if ((cecPressedMask_ & bit) != 0) return;
        cecPressedMask_ |= bit;
        seekGate_.releaseAll();
        if (!cecScrubbing_ || !seek_.isScrubbing()) cecStepper_.reset();
        cecScrubbing_ = true;
        const int segments = cecStepper_.stepForPress(direction, kit2d::ticks());
        seek_.stepSegment((direction < 0 ? -1 : 1) * segments);
        thumbnailRequestPending_ = true;
        return;
    }
    if (cecScrubbing_ && !pressed) return;
    if (pressed) {
        cecScrubbing_ = false;
        cecPressedMask_ = 0;
    }
    if (seekGate_.onPhysicalDirection(direction, pressed, seek_)) {
        thumbnailRequestPending_ = true;
    }
}

void MovieBlastApp::handleBrowserCommand(platform::UiCommand cmd) {
    if (addSourceModal_.open) {
        handleAddSourceCommand(cmd);
        return;
    }
    if (!browserView_) return;
    auto& ctrl = browserView_->controller();
    switch (cmd) {
    case platform::UiCommand::Up: ctrl.handleCommand(kitfs::ui::NavCommand::Up); break;
    case platform::UiCommand::Down: ctrl.handleCommand(kitfs::ui::NavCommand::Down); break;
    case platform::UiCommand::Left: ctrl.handleCommand(kitfs::ui::NavCommand::Left); break;
    case platform::UiCommand::Right: ctrl.handleCommand(kitfs::ui::NavCommand::Right); break;
    case platform::UiCommand::Confirm: ctrl.handleCommand(kitfs::ui::NavCommand::Confirm); break;
    case platform::UiCommand::Back: ctrl.handleCommand(kitfs::ui::NavCommand::Back); break;
    case platform::UiCommand::CycleEncoding:
        if (!ctrl.isBusy() && ctrl.focusPane() != kitfs::ui::FocusPane::CredentialsModal) {
            cycleFilenameEncoding(+1);
        }
        break;
    default: break;
    }
}

void MovieBlastApp::handlePlayerCommand(platform::UiCommand cmd) {
    hudVisibleTimer_ = 3.2f;

    if (overlay_ == PlayerOverlay::Settings) {
        handleSettingsOverlayCommand(cmd);
        return;
    }
    if (overlay_ == PlayerOverlay::Subtitles) {
        handleSubtitleOverlayCommand(cmd);
        return;
    }
    if (overlay_ == PlayerOverlay::Audio) {
        handleAudioOverlayCommand(cmd);
        return;
    }

    switch (cmd) {
    case platform::UiCommand::Confirm:
        if (seek_.isScrubbing()) {
            cecScrubbing_ = false;
            cecPressedMask_ = 0;
            cecStepper_.reset();
            // Instant commit when explicitly pressing OK/Enter while scrubbing.
            if (auto targetMs = seek_.commitSeek(); targetMs.has_value() && engine_) {
                thumbnailRequestPending_ = false;
                seekGate_.releaseAll();
                engine_->seekToMs(*targetMs);
                engine_->play();
                lastRenderedSubtitleText_.clear();
            }
        } else if (engine_) {
            engine_->togglePause();
        }
        break;

    case platform::UiCommand::Back:
        if (seek_.isScrubbing()) {
            cecScrubbing_ = false;
            cecPressedMask_ = 0;
            cecStepper_.reset();
            seekGate_.releaseAll();
            seek_.cancelScrub();
            thumbnailRequestPending_ = false;
        } else {
            closeActiveVideoToBrowser();
        }
        break;

    case platform::UiCommand::Up:
        seekGate_.releaseAll();
        rebuildSubtitleChoices();
        settingsOverlayIndex_ = 0;
        returnToSettingsFromSubmenu_ = false;
        overlay_ = PlayerOverlay::Settings;
        break;

    case platform::UiCommand::Subtitles:
        seekGate_.releaseAll();
        rebuildSubtitleChoices();
        subtitleOverlayIndex_ = 0;
        subtitleOverlayScroll_ = 0;
        returnToSettingsFromSubmenu_ = false;
        overlay_ = PlayerOverlay::Subtitles;
        break;

    case platform::UiCommand::Down:
    case platform::UiCommand::Audio:
        seekGate_.releaseAll();
        audioOverlayIndex_ = 0;
        audioOverlayScroll_ = 0;
        returnToSettingsFromSubmenu_ = false;
        overlay_ = PlayerOverlay::Audio;
        break;

    case platform::UiCommand::VolumeUp:
        if (engine_) {
            engine_->setVolume(engine_->volume() + 5);
            statusBanner_ = "VOLUME: " + std::to_string(engine_->volume()) + "%";
            statusBannerTimer_ = 1.8f;
        }
        break;

    case platform::UiCommand::VolumeDown:
        if (engine_) {
            engine_->setVolume(engine_->volume() - 5);
            statusBanner_ = "VOLUME: " + std::to_string(engine_->volume()) + "%";
            statusBannerTimer_ = 1.8f;
        }
        break;

    default:
        break;
    }
}

void MovieBlastApp::handleSettingsOverlayCommand(platform::UiCommand cmd) {
    // 0: Show Subtitles [ON/OFF]
    // 1: Subtitles (submenu >)
    // 2: Subtitle Encoding (< ... >)
    // 3: Audio Streams (submenu >)
    // 4: Filename Encoding (< ... >)
    constexpr int kRows = kSettingsRows;

    auto openSubtitlesSubmenu = [&]() {
        rebuildSubtitleChoices();
        subtitleOverlayIndex_ = 0;
        subtitleOverlayScroll_ = 0;
        for (int i = 0; i < static_cast<int>(subtitleChoices_.size()); ++i) {
            const auto& c = subtitleChoices_[static_cast<std::size_t>(i)];
            const bool active =
                (c.kind == SubtitleChoice::Kind::ExternalSidecar &&
                 activeExtSub_.has_value() && activeExtSub_->sourceUri == c.uri) ||
                (c.kind == SubtitleChoice::Kind::EmbeddedTrack && !activeExtSub_.has_value() &&
                 ((engine_ && engine_->currentEmbeddedSubtitleTrack() == c.embeddedTrackId) ||
                  selectedEmbeddedSubTrackId_ == c.embeddedTrackId));
            if (active) {
                subtitleOverlayIndex_ = i;
                break;
            }
        }
        returnToSettingsFromSubmenu_ = true;
        overlay_ = PlayerOverlay::Subtitles;
    };

    auto openAudioSubmenu = [&]() {
        const auto tracks = selectableAudioTracks();
        const int curId = engine_ ? engine_->currentAudioTrack() : -1;
        audioOverlayIndex_ = 0;
        audioOverlayScroll_ = 0;
        for (int i = 0; i < static_cast<int>(tracks.size()); ++i) {
            if (tracks[static_cast<std::size_t>(i)].id == curId) {
                audioOverlayIndex_ = i;
                break;
            }
        }
        returnToSettingsFromSubmenu_ = true;
        overlay_ = PlayerOverlay::Audio;
    };

    switch (cmd) {
    case platform::UiCommand::Up:
        settingsOverlayIndex_ = (settingsOverlayIndex_ + kRows - 1) % kRows;
        break;
    case platform::UiCommand::Down:
        settingsOverlayIndex_ = (settingsOverlayIndex_ + 1) % kRows;
        break;
    case platform::UiCommand::Left:
        if (settingsOverlayIndex_ == 0) {
            setShowSubtitles(!showSubtitles_);
        } else if (settingsOverlayIndex_ == 2) {
            cycleSubtitleEncoding(-1);
        } else if (settingsOverlayIndex_ == 4) {
            cycleFilenameEncoding(-1);
        } else if (settingsOverlayIndex_ == 5) {
            cyclePlaybackMode(-1);
        } else if (settingsOverlayIndex_ == 6) {
            cycleRemoteSeekMode(-1);
        }
        break;
    case platform::UiCommand::Right:
        if (settingsOverlayIndex_ == 0) {
            setShowSubtitles(!showSubtitles_);
        } else if (settingsOverlayIndex_ == 1) {
            openSubtitlesSubmenu();
        } else if (settingsOverlayIndex_ == 2) {
            cycleSubtitleEncoding(+1);
        } else if (settingsOverlayIndex_ == 3) {
            openAudioSubmenu();
        } else if (settingsOverlayIndex_ == 4) {
            cycleFilenameEncoding(+1);
        } else if (settingsOverlayIndex_ == 5) {
            cyclePlaybackMode(+1);
        } else if (settingsOverlayIndex_ == 6) {
            cycleRemoteSeekMode(+1);
        }
        break;
    case platform::UiCommand::Confirm:
        if (settingsOverlayIndex_ == 0) {
            setShowSubtitles(!showSubtitles_);
        } else if (settingsOverlayIndex_ == 1) {
            openSubtitlesSubmenu();
        } else if (settingsOverlayIndex_ == 2) {
            cycleSubtitleEncoding(+1);
        } else if (settingsOverlayIndex_ == 3) {
            openAudioSubmenu();
        } else if (settingsOverlayIndex_ == 4) {
            cycleFilenameEncoding(+1);
        } else if (settingsOverlayIndex_ == 5) {
            cyclePlaybackMode(+1);
        } else if (settingsOverlayIndex_ == 6) {
            cycleRemoteSeekMode(+1);
        }
        break;
    case platform::UiCommand::Subtitles:
        openSubtitlesSubmenu();
        break;
    case platform::UiCommand::Audio:
        openAudioSubmenu();
        break;
    case platform::UiCommand::Back:
        overlay_ = PlayerOverlay::None;
        break;
    default:
        break;
    }
}

void MovieBlastApp::handleSubtitleOverlayCommand(platform::UiCommand cmd) {
    const int totalRows = static_cast<int>(subtitleChoices_.size());
    if (totalRows == 0) {
        if (cmd == platform::UiCommand::Back || cmd == platform::UiCommand::Left ||
            cmd == platform::UiCommand::Subtitles) {
            overlay_ = returnToSettingsFromSubmenu_ ? PlayerOverlay::Settings : PlayerOverlay::None;
        }
        return;
    }
    subtitleOverlayIndex_ = std::clamp(subtitleOverlayIndex_, 0, totalRows - 1);
    constexpr int kMaxVisible = 7;
    auto clampScroll = [&]() {
        if (subtitleOverlayIndex_ < subtitleOverlayScroll_) {
            subtitleOverlayScroll_ = subtitleOverlayIndex_;
        } else if (subtitleOverlayIndex_ >= subtitleOverlayScroll_ + kMaxVisible) {
            subtitleOverlayScroll_ = subtitleOverlayIndex_ - kMaxVisible + 1;
        }
        const int maxScroll = std::max(0, totalRows - kMaxVisible);
        subtitleOverlayScroll_ = std::clamp(subtitleOverlayScroll_, 0, maxScroll);
    };
    clampScroll();

    switch (cmd) {
    case platform::UiCommand::Up:
        subtitleOverlayIndex_ = (subtitleOverlayIndex_ + totalRows - 1) % totalRows;
        clampScroll();
        break;
    case platform::UiCommand::Down:
        subtitleOverlayIndex_ = (subtitleOverlayIndex_ + 1) % totalRows;
        clampScroll();
        break;
    case platform::UiCommand::Confirm: {
        const auto& choice = subtitleChoices_[static_cast<std::size_t>(subtitleOverlayIndex_)];
        switch (choice.kind) {
        case SubtitleChoice::Kind::Off:
            setShowSubtitles(false);
            overlay_ = returnToSettingsFromSubmenu_ ? PlayerOverlay::Settings : PlayerOverlay::None;
            break;
        case SubtitleChoice::Kind::ExternalSidecar:
            if (auto res = fileSystem_.resolve(choice.uri); res.ok()) {
                loadExternalSubtitleResource(*res, selectedSubEncoding_, true, true);
            }
            overlay_ = returnToSettingsFromSubmenu_ ? PlayerOverlay::Settings : PlayerOverlay::None;
            break;
        case SubtitleChoice::Kind::EmbeddedTrack:
            activeExtSub_.reset();
            lastRenderedSubtitleText_.clear();
            platform_.clearSubtitle();
            selectedEmbeddedSubTrackId_ = choice.embeddedTrackId;
            pendingSavedEmbeddedSubTrackId_.reset();
            showSubtitles_ = true;
            if (engine_) engine_->setEmbeddedSubtitleTrack(choice.embeddedTrackId);
            saveActiveMoviePrefs(
                std::nullopt,
                true,
                core::SavedSubtitleKind::Embedded,
                std::string {},
                choice.embeddedTrackId,
                std::nullopt
            );
            statusBanner_ = "SUBTITLE: " + choice.label;
            statusBannerTimer_ = 2.5f;
            overlay_ = returnToSettingsFromSubmenu_ ? PlayerOverlay::Settings : PlayerOverlay::None;
            break;
        case SubtitleChoice::Kind::BrowseFile:
            overlay_ = PlayerOverlay::None;
            openBrowser(BrowserModeKind::PickSubtitle);
            break;
        }
        break;
    }
    case platform::UiCommand::Left:
    case platform::UiCommand::Back:
    case platform::UiCommand::Subtitles:
        overlay_ = returnToSettingsFromSubmenu_ ? PlayerOverlay::Settings : PlayerOverlay::None;
        break;
    default:
        break;
    }
}

void MovieBlastApp::handleAudioOverlayCommand(platform::UiCommand cmd) {
    const auto tracks = selectableAudioTracks();
    const int n = static_cast<int>(tracks.size());
    if (n == 0) {
        if (cmd == platform::UiCommand::Back || cmd == platform::UiCommand::Left ||
            cmd == platform::UiCommand::Audio) {
            overlay_ = returnToSettingsFromSubmenu_ ? PlayerOverlay::Settings : PlayerOverlay::None;
        }
        return;
    }
    audioOverlayIndex_ = std::clamp(audioOverlayIndex_, 0, n - 1);
    constexpr int kMaxVisible = 7;
    auto clampScroll = [&]() {
        if (audioOverlayIndex_ < audioOverlayScroll_) {
            audioOverlayScroll_ = audioOverlayIndex_;
        } else if (audioOverlayIndex_ >= audioOverlayScroll_ + kMaxVisible) {
            audioOverlayScroll_ = audioOverlayIndex_ - kMaxVisible + 1;
        }
        const int maxScroll = std::max(0, n - kMaxVisible);
        audioOverlayScroll_ = std::clamp(audioOverlayScroll_, 0, maxScroll);
    };
    clampScroll();

    switch (cmd) {
    case platform::UiCommand::Up:
        audioOverlayIndex_ = (audioOverlayIndex_ + n - 1) % n;
        clampScroll();
        break;
    case platform::UiCommand::Down:
        audioOverlayIndex_ = (audioOverlayIndex_ + 1) % n;
        clampScroll();
        break;
    case platform::UiCommand::Confirm:
        if (engine_) {
            const auto& tr = tracks[static_cast<std::size_t>(audioOverlayIndex_)];
            pendingSavedAudioTrackId_.reset();
            engine_->setAudioTrack(tr.id);
            saveActiveMoviePrefs(
                tr.id,
                std::nullopt,
                std::nullopt,
                std::nullopt,
                std::nullopt,
                std::nullopt
            );
            statusBanner_ = "AUDIO: " + tr.name;
            statusBannerTimer_ = 2.5f;
        }
        overlay_ = returnToSettingsFromSubmenu_ ? PlayerOverlay::Settings : PlayerOverlay::None;
        break;
    case platform::UiCommand::Left:
    case platform::UiCommand::Back:
    case platform::UiCommand::Audio:
        overlay_ = returnToSettingsFromSubmenu_ ? PlayerOverlay::Settings : PlayerOverlay::None;
        break;
    default:
        break;
    }
}

void MovieBlastApp::triggerTapSeek(int direction) {
    cecScrubbing_ = false;
    cecPressedMask_ = 0;
    if (direction == 0) return;
    hudVisibleTimer_ = 3.2f;
    seek_.stepSegment(direction < 0 ? -1 : +1);
    seekGate_.armAutoCommit();
    seekTapRippleDir_ = direction < 0 ? -1 : +1;
    seekTapRippleTimer_ = 0.75f;
    thumbnailRequestPending_ = true;
}

void MovieBlastApp::scrubTimelineAtX(float wx, int w) {
    cecScrubbing_ = false;
    cecPressedMask_ = 0;
    const int padX = (w < 600) ? 20 : 64;
    const int barX = padX;
    const int barW = std::max(80, w - padX * 2);
    const float frac = std::clamp((wx - static_cast<float>(barX)) / static_cast<float>(barW), 0.0f, 1.0f);
    const int seg = static_cast<int>(frac * static_cast<float>(std::max(1, seek_.totalSegments() - 1)));
    seek_.selectSegment(seg);
    seekGate_.armAutoCommit();
    hudVisibleTimer_ = 3.2f;
    thumbnailRequestPending_ = true;
}

void MovieBlastApp::handlePlayerTouch(platform::TouchEventPhase phase, float wx, float wy) {
    const int w = logicalW_;
    const int h = logicalH_;
    hudVisibleTimer_ = 3.2f;

    if (overlay_ != PlayerOverlay::None) {
        switch (phase) {
        case platform::TouchEventPhase::Down:
            playerTouch_ = {};
            playerTouch_.active = true;
            playerTouch_.startX = wx;
            playerTouch_.startY = wy;
            playerTouch_.lastY = wy;
            break;
        case platform::TouchEventPhase::Move:
            if (!playerTouch_.active) return;
            if (std::fabs(wy - playerTouch_.startY) > 14.0f) {
                playerTouch_.draggingOverlay = true;
            }
            if (playerTouch_.draggingOverlay) {
                playerTouch_.dragAccumY += (wy - playerTouch_.lastY);
                constexpr float kStepPx = 42.0f;
                while (playerTouch_.dragAccumY <= -kStepPx) {
                    handlePlayerCommand(platform::UiCommand::Down);
                    playerTouch_.dragAccumY += kStepPx;
                }
                while (playerTouch_.dragAccumY >= kStepPx) {
                    handlePlayerCommand(platform::UiCommand::Up);
                    playerTouch_.dragAccumY -= kStepPx;
                }
            }
            playerTouch_.lastY = wy;
            break;
        case platform::TouchEventPhase::Up: {
            const bool wasDragging = playerTouch_.draggingOverlay;
            playerTouch_ = {};
            if (!wasDragging) {
                handlePlayerTapAtWorld(wx, wy);
            }
            break;
        }
        case platform::TouchEventPhase::Cancel:
            playerTouch_ = {};
            break;
        }
        return;
    }

    const int padX = (w < 600) ? 20 : 64;
    const int barX = padX;
    const int barW = std::max(80, w - padX * 2);
    const int barY = h - 86;
    const bool inTopHud = (wy < 72.0f);
    const bool inTimeline = pointInRect(wx, wy, { barX, barY - 26, barW, 56 });

    switch (phase) {
    case platform::TouchEventPhase::Down: {
        playerTouch_ = {};
        playerTouch_.active = true;
        playerTouch_.startX = wx;
        playerTouch_.startY = wy;
        playerTouch_.lastY = wy;
        if (inTimeline) {
            playerTouch_.draggingTimeline = true;
            scrubTimelineAtX(wx, w);
        } else if (!inTopHud) {
            const float leftEdge = static_cast<float>(w) * 0.35f;
            const float rightEdge = static_cast<float>(w) * 0.65f;
            if (wx < leftEdge) {
                playerTouch_.holdSeekDir = -1;
            } else if (wx > rightEdge) {
                playerTouch_.holdSeekDir = +1;
            }
        }
        break;
    }
    case platform::TouchEventPhase::Move: {
        if (!playerTouch_.active) return;
        if (playerTouch_.draggingTimeline) {
            scrubTimelineAtX(wx, w);
        } else {
            const float dx = wx - playerTouch_.startX;
            const float dy = wy - playerTouch_.startY;
            if (!playerTouch_.holdSeekActive && (dx * dx + dy * dy) > (24.0f * 24.0f)) {
                playerTouch_.holdSeekDir = 0;
            }
        }
        break;
    }
    case platform::TouchEventPhase::Up: {
        if (!playerTouch_.active) return;
        const bool wasTimeline = playerTouch_.draggingTimeline;
        const bool wasHoldSeek = playerTouch_.holdSeekActive;
        const int holdDir = playerTouch_.holdSeekDir;
        playerTouch_ = {};

        if (wasHoldSeek && holdDir != 0) {
            dispatchSeekEdge(holdDir, false);
            return;
        }
        if (wasTimeline) {
            return;
        }
        handlePlayerTapAtWorld(wx, wy);
        break;
    }
    case platform::TouchEventPhase::Cancel: {
        if (playerTouch_.holdSeekActive && playerTouch_.holdSeekDir != 0) {
            dispatchSeekEdge(playerTouch_.holdSeekDir, false);
        }
        playerTouch_ = {};
        break;
    }
    }
}

void MovieBlastApp::handlePlayerTapAtWorld(float wx, float wy) {
    const int w = logicalW_;
    const int h = logicalH_;

    if (overlay_ == PlayerOverlay::Settings) {
        constexpr int kRows = kSettingsRows;
        const int rowPitch = settingsRowPitch(h);
        const int pw = std::min(740, w - 28);
        const int ph = 132 + kRows * rowPitch;
        const int px = (w - pw) / 2;
        const int py = (h - ph) / 2;
        if (!pointInRect(wx, wy, { px, py, pw, ph })) {
            overlay_ = PlayerOverlay::None;
            return;
        }
        for (int i = 0; i < kRows; ++i) {
            const int ry = py + 84 + i * rowPitch;
            if (pointInRect(wx, wy, { px + 18, ry, pw - 36, rowPitch - 8 })) {
                settingsOverlayIndex_ = i;
                handleSettingsOverlayCommand(platform::UiCommand::Confirm);
                return;
            }
        }
        return;
    }

    if (overlay_ == PlayerOverlay::Subtitles) {
        const int total = static_cast<int>(subtitleChoices_.size());
        const int visible = std::max(1, std::min(total, 7));
        const int pw = std::min(740, w - 28);
        const int ph = 132 + visible * 48;
        const int px = (w - pw) / 2;
        const int py = (h - ph) / 2;
        if (!pointInRect(wx, wy, { px, py, pw, ph })) {
            overlay_ = returnToSettingsFromSubmenu_ ? PlayerOverlay::Settings : PlayerOverlay::None;
            return;
        }
        if (pointInRect(wx, wy, { px, py, pw, 72 })) {
            overlay_ = returnToSettingsFromSubmenu_ ? PlayerOverlay::Settings : PlayerOverlay::None;
            return;
        }
        for (int i = 0; i < visible && (subtitleOverlayScroll_ + i) < total; ++i) {
            const int ry = py + 84 + i * 48;
            if (pointInRect(wx, wy, { px + 18, ry, pw - 36, 40 })) {
                subtitleOverlayIndex_ = subtitleOverlayScroll_ + i;
                handleSubtitleOverlayCommand(platform::UiCommand::Confirm);
                return;
            }
        }
        return;
    }

    if (overlay_ == PlayerOverlay::Audio) {
        const auto tracks = selectableAudioTracks();
        const int total = static_cast<int>(tracks.size());
        const int visible = std::max(1, std::min(total, 7));
        const int pw = std::min(700, w - 28);
        const int ph = 132 + visible * 48;
        const int px = (w - pw) / 2;
        const int py = (h - ph) / 2;
        if (!pointInRect(wx, wy, { px, py, pw, ph })) {
            overlay_ = returnToSettingsFromSubmenu_ ? PlayerOverlay::Settings : PlayerOverlay::None;
            return;
        }
        if (pointInRect(wx, wy, { px, py, pw, 72 })) {
            overlay_ = returnToSettingsFromSubmenu_ ? PlayerOverlay::Settings : PlayerOverlay::None;
            return;
        }
        for (int i = 0; i < visible && (audioOverlayScroll_ + i) < total; ++i) {
            const int ry = py + 84 + i * 48;
            if (pointInRect(wx, wy, { px + 18, ry, pw - 36, 40 })) {
                audioOverlayIndex_ = audioOverlayScroll_ + i;
                handleAudioOverlayCommand(platform::UiCommand::Confirm);
                return;
            }
        }
        return;
    }

    // Top HUD touch buttons: < BACK (top-left) and MENU (top-right)
    const int topPad = (w < 600) ? 14 : 48;
    const kit2d::Rect backBtn { topPad, 16, 98, 36 };
    const kit2d::Rect menuBtn { w - topPad - 104, 16, 104, 36 };
    if (pointInRect(wx, wy, backBtn)) {
        pendingTapTimer_ = 0.0f;
        pendingTapZone_ = 0;
        handlePlayerCommand(platform::UiCommand::Back);
        return;
    }
    if (pointInRect(wx, wy, menuBtn)) {
        pendingTapTimer_ = 0.0f;
        pendingTapZone_ = 0;
        handlePlayerCommand(platform::UiCommand::Up);
        return;
    }

    // Clicking/tapping on the timeline bar snaps cleanly to that 10-second segment!
    const int padX = (w < 600) ? 20 : 64;
    const int barX = padX;
    const int barW = std::max(80, w - padX * 2);
    const int barY = h - 86;
    if (pointInRect(wx, wy, { barX, barY - 26, barW, 56 })) {
        pendingTapTimer_ = 0.0f;
        pendingTapZone_ = 0;
        const float frac = std::clamp((wx - static_cast<float>(barX)) / static_cast<float>(barW), 0.0f, 1.0f);
        const int seg = static_cast<int>(frac * static_cast<float>(std::max(1, seek_.totalSegments() - 1)));
        if (seek_.isScrubbing() && seg == seek_.targetSegment()) {
            dispatchCommand(platform::UiCommand::Confirm);
        } else {
            scrubTimelineAtX(wx, w);
        }
        return;
    }

    // Phone & touch video tap zones:
    // - Single tap anywhere: Pause / Resume (center is instant; sides wait 280ms for double-tap)
    // - Double-tap Left (< 35%) / Right (> 65%): seek -10s / +10s (subsequent taps while scrubbing stack!)
    constexpr float kDoubleTapWindowSec = 0.28f;
    const float leftEdge = static_cast<float>(w) * 0.35f;
    const float rightEdge = static_cast<float>(w) * 0.65f;
    const int zone = (wx < leftEdge) ? -1 : ((wx > rightEdge) ? +1 : 0);

    if (seek_.isScrubbing()) {
        pendingTapTimer_ = 0.0f;
        pendingTapZone_ = 0;
        if (zone != 0) {
            triggerTapSeek(zone);
        } else {
            handlePlayerCommand(platform::UiCommand::Confirm);
        }
        return;
    }

    if (zone == 0) {
        pendingTapTimer_ = 0.0f;
        pendingTapZone_ = 0;
        handlePlayerCommand(platform::UiCommand::Confirm);
        return;
    }

    if (pendingTapTimer_ > 0.0f && pendingTapZone_ == zone) {
        pendingTapTimer_ = 0.0f;
        pendingTapZone_ = 0;
        triggerTapSeek(zone);
    } else {
        pendingTapZone_ = zone;
        pendingTapTimer_ = kDoubleTapWindowSec;
    }
}

void MovieBlastApp::handlePlayerPointer(const platform::PointerEvent& ptr) {
    if (ptr.scrollY != 0 && overlay_ != PlayerOverlay::None) {
        handlePlayerCommand(ptr.scrollY > 0 ? platform::UiCommand::Up : platform::UiCommand::Down);
        return;
    }
    if (!ptr.leftClick) return;
    const kit2d::Vec2 world = uiViewport_.unproject({ ptr.x, ptr.y });
    handlePlayerTapAtWorld(world.x, world.y);
}

void MovieBlastApp::enqueueSubtitlePreRender(const std::string& text, int maxWidthPx, float fontSizePx) {
    if (text.empty() || maxWidthPx <= 32 || fontSizePx <= 6.0f) return;
    const int fontDeci = static_cast<int>(std::lround(fontSizePx * 10.0f));
    std::lock_guard<std::mutex> lock(subtitleCacheMutex_);
    if (subtitleWorkerStop_) return;
    for (const auto& entry : subtitleCache_) {
        if (entry.maxWidthPx == maxWidthPx && entry.fontSizeDeciPx == fontDeci && entry.text == text) {
            return;
        }
    }
    for (const auto& job : subtitleRenderQueue_) {
        if (job.maxWidthPx == maxWidthPx &&
            static_cast<int>(std::lround(job.fontSizePx * 10.0f)) == fontDeci &&
            job.text == text) {
            return;
        }
    }
    if (subtitleRenderQueue_.size() >= 6) {
        subtitleRenderQueue_.pop_front();
    }
    subtitleRenderQueue_.push_back({ text, maxWidthPx, fontSizePx });
    if (!subtitleWorker_.joinable()) {
        subtitleWorker_ = std::thread(&MovieBlastApp::subtitlePreRenderLoop, this);
    }
    subtitleCacheCv_.notify_one();
}

void MovieBlastApp::stopSubtitlePreRenderWorker() {
    {
        std::lock_guard<std::mutex> lock(subtitleCacheMutex_);
        subtitleWorkerStop_ = true;
        subtitleRenderQueue_.clear();
    }
    subtitleCacheCv_.notify_all();
    if (subtitleWorker_.joinable()) {
        subtitleWorker_.join();
    }
    std::lock_guard<std::mutex> lock(subtitleCacheMutex_);
    subtitleCache_.clear();
    subtitleWorkerStop_ = false;
}

void MovieBlastApp::subtitlePreRenderLoop() {
    while (true) {
        SubtitleRenderJob job;
        {
            std::unique_lock<std::mutex> lock(subtitleCacheMutex_);
            subtitleCacheCv_.wait(lock, [this]() {
                return subtitleWorkerStop_ || !subtitleRenderQueue_.empty();
            });
            if (subtitleWorkerStop_) {
                break;
            }
            job = std::move(subtitleRenderQueue_.front());
            subtitleRenderQueue_.pop_front();
        }

        auto bmp = subtitles::renderSubtitleUtf8(job.text, job.maxWidthPx, job.fontSizePx);
        const int fontDeci = static_cast<int>(std::lround(job.fontSizePx * 10.0f));
        std::lock_guard<std::mutex> lock(subtitleCacheMutex_);
        if (subtitleWorkerStop_) {
            break;
        }
        if (subtitleCache_.size() >= 10) {
            subtitleCache_.pop_front();
        }
        subtitleCache_.push_back({ std::move(job.text), job.maxWidthPx, fontDeci, std::move(bmp) });
    }
    subtitles::shutdownSubtitleRenderer();
}

void MovieBlastApp::updateActiveSubtitleTexture() {
    if (!showSubtitles_ || !activeExtSub_.has_value()) {
        if (!lastRenderedSubtitleText_.empty() || platform_.hasSubtitle()) {
            lastRenderedSubtitleText_.clear();
            platform_.clearSubtitle();
        }
        return;
    }

    const std::int64_t tMs = seek_.displayTimeMs();
    const std::string text = activeExtSub_->textAtMs(tMs);
    const auto output = platform_.physicalOutputSize();
    const float pixelScale = std::clamp(std::min(
        static_cast<float>(output.x) / static_cast<float>(std::max(1, logicalW_)),
        static_cast<float>(output.y) / static_cast<float>(std::max(1, logicalH_))), 1.0f, 4.0f);
    const int maxW = std::max(280, logicalW_ - (isPhoneLayout() ? 32 : 160));
    const float fontPx = isPhoneLayout() ? 24.0f : 38.0f;
    const int targetMaxW = static_cast<int>(std::lround(static_cast<float>(maxW) * pixelScale));
    const float targetFontPx = fontPx * pixelScale;

    // Pre-render the next 2 upcoming cues on the background worker thread so cue
    // transitions hit the cache with zero main-thread CPU rasterization hitch.
    if (!activeExtSub_->cues.empty()) {
        const auto& cues = activeExtSub_->cues;
        auto it = std::upper_bound(cues.begin(), cues.end(), tMs,
            [](std::int64_t t, const subtitles::SubtitleCue& c) { return t < c.startMs; });
        for (int ahead = 0; ahead < 2 && it != cues.end(); ++ahead, ++it) {
            if (!it->textUtf8.empty()) {
                enqueueSubtitlePreRender(it->textUtf8, targetMaxW, targetFontPx);
            }
        }
    }

    if (text == lastRenderedSubtitleText_ && pixelScale == lastSubtitlePixelScale_ &&
        maxW == lastSubtitleLogicalWidth_ && fontPx == lastSubtitleFontSize_) {
        return;
    }
    lastRenderedSubtitleText_ = text;
    lastSubtitlePixelScale_ = pixelScale;
    lastSubtitleLogicalWidth_ = maxW;
    lastSubtitleFontSize_ = fontPx;
    if (text.empty()) {
        platform_.clearSubtitle();
        return;
    }

    const int fontDeci = static_cast<int>(std::lround(targetFontPx * 10.0f));
    std::optional<subtitles::RenderedSubtitleBitmap> cached;
    {
        std::lock_guard<std::mutex> lock(subtitleCacheMutex_);
        for (const auto& entry : subtitleCache_) {
            if (entry.maxWidthPx == targetMaxW && entry.fontSizeDeciPx == fontDeci && entry.text == text) {
                cached = entry.bitmap;
                break;
            }
        }
    }
    if (cached.has_value()) {
        platform_.uploadSubtitle(*cached, pixelScale);
        return;
    }
    const auto bmp = subtitles::renderSubtitleUtf8(text, targetMaxW, targetFontPx);
    platform_.uploadSubtitle(bmp, pixelScale);
}

void MovieBlastApp::flushThumbnailRequests() {
    if (!thumbnailRequestPending_) return;
    thumbnailRequestPending_ = false;
    if (thumbnails_) thumbnails_->requestPrioritySegments(seek_.priorityThumbnailSegments(3));
}

void MovieBlastApp::updateThumbnailTextureForActiveSegment() {
    if (!thumbnails_) return;
    const int seg = seek_.targetSegment();
    if (platform_.uploadedThumbnailSegment() == seg) return;
    if (auto thumb = thumbnails_->getThumbnail(seg); thumb.has_value()) {
        platform_.uploadThumbnail(*thumb);
    }
}

void MovieBlastApp::renderSingleFrame() {
    renderFrame();
}

void MovieBlastApp::renderFrame() {
    auto& g = platform_.graphics();

    const auto desiredLogical = computeLogicalUiSize();
    if (desiredLogical.x != logicalW_ || desiredLogical.y != logicalH_) {
        logicalW_ = desiredLogical.x;
        logicalH_ = desiredLogical.y;
        uiViewport_ = kit2d::Viewport {
            static_cast<float>(logicalW_),
            static_cast<float>(logicalH_),
            kit2d::Viewport::Fit
        };
    }
    uiViewport_.update(logicalW_, logicalH_);

    g.setLogicalSize(logicalW_, logicalH_);

    const int w = logicalW_;
    const int h = logicalH_;

    const bool nativeVideo = screen_ == AppScreen::Player && engine_ && engine_->usesNativeVideoOutput();
    g.setColor(0, 0, 0, nativeVideo ? 0 : 255);
    g.clear();

    if (screen_ == AppScreen::Browser) {
        renderBrowser(g, w, h);
        if (addSourceModal_.open) {
            renderAddSourceModal(g, w, h);
        }
    } else {
        renderPlayer(g, w, h);
    }

    if (!statusBanner_.empty()) {
        const int maxChars = std::max(24, (w - 48) / 12);
        const std::string bannerText = truncateText(statusBanner_, static_cast<std::size_t>(maxChars));
        const int bw = std::min(w - 24, BitmapFont::measureWidth(bannerText, 2) + 32);
        const int bx = (w - bw) / 2;
        const int by = (screen_ == AppScreen::Browser && isPhoneLayout()) ? (h - 96) : 20;
        g.setColor(16, 18, 26, 235);
        g.fillRect({ bx, by, bw, 36 });
        g.setColor(229, 9, 20, 255);
        g.drawRect({ bx, by, bw, 36 });
        BitmapFont::drawTextCentered(g, bannerText, w / 2, by + 11, 2, 245, 247, 250);
    }

    g.present();
}

bool MovieBlastApp::handleBrowserEncodingPillTap(float wx, float wy) {
    if (!browserView_ || addSourceModal_.open) return false;
    const auto& ctrl = browserView_->controller();
    if (ctrl.hasOverlay()) {
        return false;
    }

    const kit2d::Rect pill = isPhoneLayout()
        ? kit2d::Rect { logicalW_ - 116, 11, 104, 30 }
        : kit2d::Rect { logicalW_ - 274, 46, 250, 28 };
    if (pointInRect(wx, wy, pill)) {
        cycleFilenameEncoding(+1);
        return true;
    }
    return false;
}

bool MovieBlastApp::handleBrowserEncodingPillClick(const platform::PointerEvent& ptr) {
    if (!ptr.leftClick) return false;
    const kit2d::Vec2 world = uiViewport_.unproject({ ptr.x, ptr.y });
    return handleBrowserEncodingPillTap(world.x, world.y);
}

void MovieBlastApp::renderBrowser(kit2d::Graphics& g, int w, int h) {
    if (!browserView_) return;
    kit2d::Viewport localVp {
        static_cast<float>(w),
        static_cast<float>(h),
        kit2d::Viewport::Fit
    };
    localVp.update(w, h);
    spriteBatch_.setProjection(localVp.getProjection());
    spriteBatch_.begin(g);
    browserView_->render(spriteBatch_, kit2d::Rect { 0, 0, w, h });
    spriteBatch_.end();

    // Subtle clickable/tappable pill showing active KitFS default filename encoding.
    if (!addSourceModal_.open) {
        const auto& ctrl = browserView_->controller();
        if (!ctrl.hasOverlay()) {
            std::string keyUpper(kitfs::textEncodingKey(selectedFsEncoding_));
            std::transform(keyUpper.begin(), keyUpper.end(), keyUpper.begin(), [](unsigned char c) {
                return static_cast<char>(std::toupper(c));
            });
            const bool phone = isPhoneLayout();
            const std::string pillText = phone ? ("ENC:" + keyUpper) : ("ENC: " + keyUpper + " [E]");
            const kit2d::Rect pill = phone
                ? kit2d::Rect { w - 116, 11, 104, 30 }
                : kit2d::Rect { w - 274, 46, 250, 28 };
            g.setColor(26, 30, 42, 238);
            g.fillRect(pill);
            g.setColor(selectedFsEncoding_ == kitfs::TextEncoding::Auto ? 66 : 229,
                       selectedFsEncoding_ == kitfs::TextEncoding::Auto ? 74 : 9,
                       selectedFsEncoding_ == kitfs::TextEncoding::Auto ? 92 : 20,
                       255);
            g.drawRect(pill);
            BitmapFont::drawTextCentered(
                g, pillText, pill.x + pill.width / 2, pill.y + (phone ? 8 : 7), 2, 245, 247, 250
            );
        }
    }
}

void MovieBlastApp::renderAddSourceModal(kit2d::Graphics& g, int w, int h) {
    g.setColor(0, 0, 0, 205);
    g.fillRect({ 0, 0, w, h });

    const auto& proto = kSourceProtos[static_cast<std::size_t>(addSourceModal_.protocolIndex)];
    const int fieldRows = proto.isRemote ? (proto.isSmb ? 8 : 7) : 3;
    const int mw = std::min(820, w - 24);
    const int rowPitch = (w < 600) ? 40 : 44;
    const int baseH = 152 + fieldRows * rowPitch;
    const int mh = addSourceModal_.oskOpen ? (baseH + 178) : baseH;
    const int mx = (w - mw) / 2;
    const int my = std::max(12, (h - mh) / 2);
    const int labelW = (w < 600) ? 116 : 220;
    const int maxValChars = std::max(14, (mw - labelW - 36) / 12);
    drawPanel(g, { mx, my, mw, mh }, true);

    BitmapFont::drawText(
        g,
        (w < 600) ? "ADD NETWORK SOURCE" : "ADD SMB / WEBDAVS / FTP / LOCAL SOURCE",
        mx + 18,
        my + 16,
        (w < 600) ? 2 : 3,
        229,
        9,
        20
    );
    BitmapFont::drawText(
        g,
        truncateText(
            isPhoneLayout()
                ? "TAP FIELDS TO EDIT  |  BLANK USER = GUEST"
                : "TYPE DIRECTLY OR PRESS OK FOR ON-SCREEN KEYBOARD",
            static_cast<std::size_t>(std::max(24, (mw - 36) / 12))
        ),
        mx + 18,
        my + (w < 600 ? 44 : 50),
        2,
        156,
        164,
        178
    );

    auto drawField = [&](int fy, const char* name, const std::string& val, bool isPlaceholder,
                         AddSourceModalState::Field field) {
        const bool focused = !addSourceModal_.oskOpen && addSourceModal_.focusedField == field;
        BitmapFont::drawText(g, name, mx + 18, fy + 10, 2, 186, 194, 208);
        const kit2d::Rect box { mx + labelW, fy, mw - labelW - 18, rowPitch - 6 };
        drawPanel(g, box, focused);
        std::string display = val;
        if (focused && field != AddSourceModalState::Field::Protocol &&
            field != AddSourceModalState::Field::SaveCredentials &&
            field != AddSourceModalState::Field::FilenameEncoding) {
            display = isPlaceholder ? "_" : (display + "_");
        }
        const std::uint8_t c = (isPlaceholder && !focused) ? 136 : 245;
        BitmapFont::drawText(
            g, truncateText(display, static_cast<std::size_t>(maxValChars)),
            box.x + 10, box.y + 10, 2, c, c, c
        );
    };

    int fy = my + 78;
    drawField(fy, "PROTOCOL", std::string("< ") + proto.displayName + " >", false, AddSourceModalState::Field::Protocol);
    fy += rowPitch;
    drawField(fy, (w < 600) ? "LABEL" : "LABEL (OPT)", addSourceModal_.label.empty() ? "MOVIE NAS" : addSourceModal_.label, addSourceModal_.label.empty(), AddSourceModalState::Field::Label);
    fy += rowPitch;
    drawField(fy, proto.isSmb ? ((w < 600) ? "HOST/SHR" : "SERVER/SHARE") : (proto.isRemote ? "HOST/DIR" : "PATH"),
        addSourceModal_.location.empty() ? proto.placeholder : addSourceModal_.location,
        addSourceModal_.location.empty(), AddSourceModalState::Field::Location);
    fy += rowPitch;

    if (proto.isRemote) {
        drawField(fy, (w < 600) ? "USER" : "USER (OPT)", addSourceModal_.username.empty() ? "(GUEST)" : addSourceModal_.username,
            addSourceModal_.username.empty(), AddSourceModalState::Field::Username);
        fy += rowPitch;
        const std::string masked(addSourceModal_.password.size(), '*');
        drawField(fy, (w < 600) ? "PASS" : "PASS (OPT)", masked.empty() ? "(OPT)" : masked, masked.empty(), AddSourceModalState::Field::Password);
        fy += rowPitch;
        if (proto.isSmb) {
            drawField(fy, "DOMAIN", addSourceModal_.domain.empty() ? "(OPT)" : addSourceModal_.domain,
                addSourceModal_.domain.empty(), AddSourceModalState::Field::Domain);
            fy += rowPitch;
        }
        drawField(
            fy,
            (w < 600) ? "SAVE" : "SAVE LOGIN",
            addSourceModal_.saveCredentials ? "[ON] AUTO-RECONNECT" : "[OFF] SESSION ONLY",
            false,
            AddSourceModalState::Field::SaveCredentials
        );
        fy += rowPitch;
        std::string encVal;
        if (addSourceModal_.filenameEncodingIndex == 0) {
            encVal = "< DEFAULT (" + std::string(kitfs::textEncodingKey(selectedFsEncoding_)) + ") >";
        } else {
            const auto& encs = kitfs::supportedTextEncodings();
            const std::size_t idx = static_cast<std::size_t>(addSourceModal_.filenameEncodingIndex - 1);
            encVal = "< " + std::string(kitfs::textEncodingDisplayName(
                idx < encs.size() ? encs[idx].encoding : kitfs::TextEncoding::Auto
            )) + " >";
        }
        drawField(fy, (w < 600) ? "ENCODING" : "FILENAME ENC", encVal, false, AddSourceModalState::Field::FilenameEncoding);
        fy += rowPitch;
    }

    const int btnY = fy + 8;
    const int btnW = (mw - 52) / 2;
    const bool subFocus = !addSourceModal_.oskOpen && addSourceModal_.focusedField == AddSourceModalState::Field::Submit;
    const bool canFocus = !addSourceModal_.oskOpen && addSourceModal_.focusedField == AddSourceModalState::Field::Cancel;
    drawPanel(g, { mx + 18, btnY, btnW, 42 }, subFocus, subFocus);
    BitmapFont::drawTextCentered(g, "ADD & BROWSE", mx + 18 + btnW / 2, btnY + 14, 2, 245, 247, 250);
    drawPanel(g, { mx + 34 + btnW, btnY, btnW, 42 }, canFocus);
    BitmapFont::drawTextCentered(g, "CANCEL", mx + 34 + btnW + btnW / 2, btnY + 14, 2, 245, 247, 250);

    if (addSourceModal_.oskOpen) {
        const auto& rows = kitfs::ui::BrowserController::oskRows(addSourceModal_.oskUpper);
        const int oskY = btnY + 52;
        constexpr int keyH = 28;
        constexpr int keyGap = 4;
        for (int r = 0; r < static_cast<int>(rows.size()); ++r) {
            const auto& rowStr = rows[static_cast<std::size_t>(r)];
            const int cols = static_cast<int>(rowStr.size());
            const int keyW = (mw - 36 - keyGap * (cols - 1)) / cols;
            for (int c = 0; c < cols; ++c) {
                const bool kf = (addSourceModal_.oskRow == r && addSourceModal_.oskCol == c);
                const kit2d::Rect kr { mx + 18 + c * (keyW + keyGap), oskY + r * (keyH + keyGap), keyW, keyH };
                drawPanel(g, kr, kf, kf);
                BitmapFont::drawTextCentered(g, std::string(1, rowStr[static_cast<std::size_t>(c)]), kr.x + kr.width / 2, kr.y + 7, 2, 245, 247, 250);
            }
        }
        constexpr std::array<const char*, 4> utils { "SHIFT", "SPACE", "BKSP", "DONE" };
        const int utilRow = static_cast<int>(rows.size());
        const int utilW = (mw - 36 - keyGap * 3) / 4;
        const int utilY = oskY + utilRow * (keyH + keyGap);
        for (int c = 0; c < 4; ++c) {
            const bool kf = (addSourceModal_.oskRow == utilRow && addSourceModal_.oskCol == c);
            const kit2d::Rect kr { mx + 18 + c * (utilW + keyGap), utilY, utilW, keyH };
            drawPanel(g, kr, kf, kf);
            BitmapFont::drawTextCentered(g, utils[static_cast<std::size_t>(c)], kr.x + kr.width / 2, utilY + 7, 2, 245, 247, 250);
        }
    }
}

void MovieBlastApp::renderPlayer(kit2d::Graphics& g, int w, int h) {
    // 1. Video frame (aspect-preserving letterbox/pillarbox)
    if (platform_.hasVideoFrame() && platform_.videoWidth() > 0 && platform_.videoHeight() > 0) {
        const float aspect = static_cast<float>(platform_.videoWidth()) /
            static_cast<float>(platform_.videoHeight());
        int dstW = w;
        int dstH = static_cast<int>(static_cast<float>(w) / aspect);
        if (dstH > h) {
            dstH = h;
            dstW = static_cast<int>(static_cast<float>(h) * aspect);
        }
        platform_.renderVideoFrame((w - dstW) / 2, (h - dstH) / 2, dstW, dstH);
    } else if (!(engine_ && engine_->usesNativeVideoOutput())) {
        BitmapFont::drawTextCentered(g, "LOADING STREAM...", w / 2, h / 2 - 14, 3, 186, 194, 208);
    }

    const bool hudVisible = hudVisibleTimer_ > 0.0f ||
        seek_.isScrubbing() ||
        overlay_ != PlayerOverlay::None ||
        (engine_ && engine_->state() == media::PlaybackState::Paused);

    // 1.5 Visual tap-seek zone ripple feedback on Left / Right side of screen
    if (seekTapRippleTimer_ > 0.0f && seekTapRippleDir_ != 0 && overlay_ == PlayerOverlay::None) {
        const float alpha01 = std::clamp(seekTapRippleTimer_ / 0.75f, 0.0f, 1.0f);
        const int zoneW = std::max(120, static_cast<int>(static_cast<float>(w) * 0.30f));
        const int zoneX = (seekTapRippleDir_ < 0) ? 0 : (w - zoneW);
        const auto bgAlpha = static_cast<std::uint8_t>(std::lround(72.0f * alpha01));
        g.setColor(229, 9, 20, bgAlpha);
        g.fillRect({ zoneX, 72, zoneW, std::max(80, h - 208) });

        const std::string deltaText = seek_.isScrubbing()
            ? core::SegmentSeekController::formatSignedDelta(seek_.scrubDeltaMs())
            : (seekTapRippleDir_ < 0 ? "-10s" : "+10s");
        const std::string pillLabel = (seekTapRippleDir_ < 0)
            ? ("<< " + deltaText)
            : (deltaText + " >>");
        const int pillW = std::min(zoneW - 16, BitmapFont::measureWidth(pillLabel, 2) + 28);
        const int pillX = zoneX + (zoneW - pillW) / 2;
        const int pillY = h / 2 - 22;
        g.setColor(16, 18, 26, static_cast<std::uint8_t>(std::lround(220.0f * alpha01)));
        g.fillRect({ pillX, pillY, pillW, 44 });
        g.setColor(229, 9, 20, static_cast<std::uint8_t>(std::lround(255.0f * alpha01)));
        g.drawRect({ pillX, pillY, pillW, 44 });
        BitmapFont::drawTextCentered(g, pillLabel, pillX + pillW / 2, pillY + 15, 2, 245, 247, 250);
    }

    // 2. Crisp Unicode subtitle texture (lifted cleanly above HUD when HUD is visible)
    if (platform_.hasSubtitle()) {
        const int subBottomY = seek_.isScrubbing()
            ? (h - 320)
            : (hudVisible ? (h - 146) : (h - 40));
        platform_.renderSubtitle(w / 2, subBottomY);
    }

    // 3. Minimalist Netflix-style HUD
    if (hudVisible) {
        renderPlayerHud(g, w, h);
    }

    // 4. Playback Settings / Subtitles / Audio popups
    if (overlay_ == PlayerOverlay::Settings) {
        renderSettingsOverlay(g, w, h);
    } else if (overlay_ == PlayerOverlay::Subtitles) {
        renderSubtitleOverlay(g, w, h);
    } else if (overlay_ == PlayerOverlay::Audio) {
        renderAudioOverlay(g, w, h);
    }
}

void MovieBlastApp::renderPlayerHud(kit2d::Graphics& g, int w, int h) {
    const bool narrow = (w < 680);
    const bool phone = isPhoneLayout();
    const int topPad = narrow ? 14 : 48;

    // Subtle top bar
    g.setColor(8, 10, 15, 195);
    g.fillRect({ 0, 0, w, 68 });

    // Top-left touch/click < BACK button (Phone & Desktop)
    const kit2d::Rect backBtn { topPad, 16, 98, 36 };
    drawPanel(g, backBtn, false);
    BitmapFont::drawTextCentered(g, "< BACK", backBtn.x + backBtn.width / 2, backBtn.y + 11, 2, 245, 247, 250);

    // Top-right touch/click MENU button (opens Subtitles / Audio / Settings overlay)
    const kit2d::Rect menuBtn { w - topPad - 104, 16, 104, 36 };
    drawPanel(g, menuBtn, false);
    BitmapFont::drawTextCentered(g, "MENU", menuBtn.x + menuBtn.width / 2, menuBtn.y + 11, 2, 245, 247, 250);

    int titleLeft = backBtn.x + backBtn.width + 12;
    if (!narrow) {
        const std::string badge(kitfs::protocolBadge(activeVideoProtocol_));
        const int badgeW = BitmapFont::measureWidth(badge, 2) + 18;
        g.setColor(229, 9, 20, 235);
        g.fillRect({ titleLeft, 20, badgeW, 28 });
        BitmapFont::drawText(g, badge, titleLeft + 9, 27, 2, 245, 247, 250);
        titleLeft += badgeW + 12;
    }

    const int titleAvailW = std::max(40, menuBtn.x - 12 - titleLeft);
    const std::size_t maxTitleChars = static_cast<std::size_t>(std::max(8, titleAvailW / 12));
    BitmapFont::drawText(
        g,
        truncateText(activeVideoTitle_, maxTitleChars),
        titleLeft,
        26,
        2,
        245,
        247,
        250
    );

    auto formatStepSpeedLabel = [&](int stepSegs) -> std::string {
        const std::int64_t stepSec = static_cast<std::int64_t>(stepSegs) * (seek_.segmentDurationMs() / 1000);
        if (stepSec >= 60 && (stepSec % 60) == 0) {
            return std::to_string(stepSec / 60) + "M";
        }
        return std::to_string(stepSec) + "S";
    };

    if (!narrow) {
        std::string rightStatus;
        if (seek_.isScrubbing()) {
            if (cecScrubbing_) {
                rightStatus = "CEC NEXT: " + formatStepSpeedLabel(cecStepper_.nextStep(kit2d::ticks())) + "  |  OK TO JUMP";
            } else if (seekGate_.isAnyHeld()) {
                const std::string dirArrow = seekGate_.activeDirection() >= 0 ? ">> " : "<< ";
                rightStatus = "SEEKING " + dirArrow + formatStepSpeedLabel(seekGate_.currentStepSegments()) + "/STEP";
            } else {
                rightStatus = "JUMPING TO " + core::SegmentSeekController::formatTimestamp(seek_.targetTimeMs()) + "...";
            }
        } else if (engine_ && engine_->state() == media::PlaybackState::Paused) {
            rightStatus = "PAUSED";
        } else if (showSubtitles_ && activeExtSub_.has_value()) {
            rightStatus = "SUB: " + std::string(subtitles::encodingDisplayName(activeExtSub_->resolvedEncoding));
        } else if (!showSubtitles_) {
            rightStatus = "SUB: OFF";
        }
        if (!rightStatus.empty()) {
            const int rw = BitmapFont::measureWidth(rightStatus, 2);
            const int statusX = menuBtn.x - 16 - rw;
            if (statusX > titleLeft + 160) {
                BitmapFont::drawText(g, rightStatus, statusX, 26, 2, 186, 194, 208);
            }
        }
    }

    // Subtle bottom HUD bar
    g.setColor(8, 10, 15, 205);
    g.fillRect({ 0, h - 134, w, 134 });

    const int padX = narrow ? 20 : 64;
    const int barX = padX;
    const int barW = std::max(80, w - padX * 2);
    const int barY = h - 86;
    const int barH = phone ? 12 : 10;

    // Track background
    g.setColor(64, 70, 84, 230);
    g.fillRect({ barX, barY, barW, barH });

    // Played progress in Netflix crimson
    const int playedW = static_cast<int>(seek_.playbackFraction() * static_cast<float>(barW));
    g.setColor(229, 9, 20, 255);
    g.fillRect({ barX, barY, playedW, barH });

    // Active playhead / scrub marker
    const float activeFrac = seek_.isScrubbing() ? seek_.targetFraction() : seek_.playbackFraction();
    const int markerX = barX + static_cast<int>(activeFrac * static_cast<float>(barW));
    g.setColor(245, 247, 250, 255);
    g.fillRect({ markerX - 4, barY - 6, 8, barH + 12 });

    // Floating 10-second preview thumbnail card whenever scrubbing!
    if (seek_.isScrubbing()) {
        const int cardW = std::min(256, w - 32);
        const int cardH = 186;
        const int cardX = std::clamp(markerX - cardW / 2, 16, std::max(16, w - cardW - 16));
        const int cardY = barY - cardH - 18;

        drawPanel(g, { cardX, cardY, cardW, cardH }, true);

        const int thumbX = cardX + 8;
        const int thumbY = cardY + 8;
        const int thumbW = cardW - 16;
        const int thumbH = 135;

        if (platform_.uploadedThumbnailSegment() == seek_.targetSegment()) {
            platform_.renderThumbnail(thumbX, thumbY, thumbW, thumbH);
        } else {
            g.setColor(16, 18, 26, 255);
            g.fillRect({ thumbX, thumbY, thumbW, thumbH });
            BitmapFont::drawTextCentered(
                g,
                "LOADING PREVIEW...",
                thumbX + thumbW / 2,
                thumbY + thumbH / 2 - 7,
                2,
                148,
                156,
                170
            );
        }

        if (cecScrubbing_ || (seekGate_.isAnyHeld() && seekGate_.currentStepSegments() > 1)) {
            const std::string spd = cecScrubbing_
                ? "NEXT " + formatStepSpeedLabel(cecStepper_.nextStep(kit2d::ticks()))
                : (seekGate_.activeDirection() >= 0 ? ">> " : "<< ") +
                    formatStepSpeedLabel(seekGate_.currentStepSegments());
            const int sw = BitmapFont::measureWidth(spd, 2) + 14;
            g.setColor(229, 9, 20, 230);
            g.fillRect({ thumbX + thumbW - sw - 6, thumbY + 6, sw, 24 });
            BitmapFont::drawText(g, spd, thumbX + thumbW - sw + 1, thumbY + 11, 2, 245, 247, 250);
        }

        const std::string targetStr = core::SegmentSeekController::formatTimestamp(seek_.targetTimeMs());
        const std::string deltaStr = core::SegmentSeekController::formatSignedDelta(seek_.scrubDeltaMs());
        BitmapFont::drawText(g, targetStr, cardX + 12, cardY + 154, 2, 245, 247, 250);
        const int dw = BitmapFont::measureWidth(deltaStr, 2);
        BitmapFont::drawText(g, deltaStr, cardX + cardW - 12 - dw, cardY + 154, 2, 229, 9, 20);
    }

    // Current time & Total duration labels
    const std::string curLabel = core::SegmentSeekController::formatTimestamp(seek_.displayTimeMs());
    const std::string durLabel = core::SegmentSeekController::formatTimestamp(seek_.durationMs());
    BitmapFont::drawText(g, curLabel, barX, barY + 22, 2, 245, 247, 250);
    const int durW = BitmapFont::measureWidth(durLabel, 2);
    BitmapFont::drawText(g, durLabel, barX + barW - durW, barY + 22, 2, 186, 194, 208);

    // Simple 1-line controls legend
    const char* hint = cecScrubbing_ && seek_.isScrubbing()
        ? (narrow ? "L/R: SEEK  |  OK: JUMP  |  BACK: CANCEL"
                  : "FAST CLICKS: BIGGER STEPS  |  PAUSE/REVERSE: 10S  |  OK: JUMP  |  BACK: CANCEL")
        : phone
        ? (seek_.isScrubbing()
            ? "TAP/HOLD SIDES: SEEK  |  RELEASE: JUMP"
            : "DOUBLE-TAP SIDES: -10S/+10S  |  TAP: PAUSE/PLAY")
        : (seek_.isScrubbing()
            ? "HOLD LEFT/RIGHT: ACCELERATE SEEK   |   RELEASE: JUMP AUTOMATICALLY   |   BACK: CANCEL"
            : "LEFT/RIGHT: 10S SEEK   |   OK: PAUSE   |   UP: SETTINGS (SUBS & AUDIO)   |   BACK: FILES");
    const std::size_t hintMax = static_cast<std::size_t>(std::max(24, (w - 24) / 12));
    BitmapFont::drawTextCentered(g, truncateText(hint, hintMax), w / 2, h - 32, 2, 156, 164, 178);
}

void MovieBlastApp::renderSettingsOverlay(kit2d::Graphics& g, int w, int h) {
    constexpr int kRows = kSettingsRows;
    const int rowPitch = settingsRowPitch(h);
    const int pw = std::min(740, w - 28);
    const int ph = 132 + kRows * rowPitch;
    const int px = (w - pw) / 2;
    const int py = (h - ph) / 2;
    const bool narrow = (pw < 560);
    drawPanel(g, { px, py, pw, ph }, true);

    BitmapFont::drawText(g, "PLAYBACK SETTINGS", px + 18, py + 20, narrow ? 2 : 3, 229, 9, 20);
    BitmapFont::drawText(
        g,
        truncateText(
            narrow ? "TAP A ROW TO TOGGLE OR CHOOSE" : "SUBTITLES, AUDIO, ENCODING AND PLAYBACK COMPATIBILITY",
            static_cast<std::size_t>(std::max(20, (pw - 36) / 12))
        ),
        px + 18,
        py + 52,
        2,
        156,
        164,
        178
    );

    const int subTrackCount = std::max(0, static_cast<int>(subtitleChoices_.size()) - 1);
    const int audioCount = static_cast<int>(selectableAudioTracks().size());
    const std::size_t valMaxChars = narrow ? 14u : 28u;

    struct MenuRow {
        std::string title;
        std::string value;
        bool highlightGreen { false };
    };
    const std::array<MenuRow, kRows> rows { {
        {
            narrow ? "SHOW SUBS" : "SHOW SUBTITLES",
            showSubtitles_ ? "[ ON ]" : "[ OFF ]",
            showSubtitles_
        },
        {
            "SUBTITLES (" + std::to_string(subTrackCount) + ")",
            truncateText(activeSubtitleSummary(), valMaxChars) + " >",
            false
        },
        {
            narrow ? "SUB ENCODING" : "SUBTITLE ENCODING",
            "< " + truncateText(subtitles::encodingDisplayName(selectedSubEncoding_), valMaxChars) + " >",
            false
        },
        {
            "AUDIO (" + std::to_string(audioCount) + ")",
            truncateText(activeAudioSummary(), valMaxChars) + " >",
            false
        },
        {
            narrow ? "FILE ENCODING" : "FILENAME ENCODING",
            "< " + truncateText(kitfs::textEncodingDisplayName(selectedFsEncoding_), valMaxChars) + " >",
            false
        },
        {
            "PLAYBACK MODE",
            "< " + std::string(core::playbackModeDisplayName(selectedPlaybackMode_)) + " >",
            false
        },
        {
            "REMOTE SEEK",
            "< " + std::string(core::remoteSeekModeDisplayName(config_->remoteSeekMode())) + " >",
            false
        }
    } };

    int y = py + 84;
    for (int i = 0; i < kRows; ++i) {
        const bool focused = (settingsOverlayIndex_ == i);
        drawPanel(g, { px + 18, y, pw - 36, rowPitch - 8 }, focused, focused);
        BitmapFont::drawText(g, rows[static_cast<std::size_t>(i)].title, px + 30, y + 15, 2, 245, 247, 250);

        const std::string& val = rows[static_cast<std::size_t>(i)].value;
        const int vw = BitmapFont::measureWidth(val, 2);
        const bool greenVal = rows[static_cast<std::size_t>(i)].highlightGreen && !focused;
        BitmapFont::drawText(
            g,
            val,
            px + pw - 30 - vw,
            y + 15,
            2,
            greenVal ? 74 : 245,
            greenVal ? 222 : 247,
            greenVal ? 128 : 250
        );
        y += rowPitch;
    }

    const char* footer = narrow
        ? "TAP OUTSIDE OR BACK TO CLOSE"
        : "UP/DOWN: MOVE   |   OK/RIGHT: TOGGLE OR OPEN   |   LEFT/RIGHT: ENCODING   |   BACK: CLOSE";
    BitmapFont::drawTextCentered(
        g,
        truncateText(footer, static_cast<std::size_t>(std::max(20, (pw - 24) / 12))),
        px + pw / 2,
        py + ph - 26,
        2,
        156,
        164,
        178
    );
}

void MovieBlastApp::renderSubtitleOverlay(kit2d::Graphics& g, int w, int h) {
    const int total = static_cast<int>(subtitleChoices_.size());
    constexpr int kMaxVisible = 7;
    const int visible = std::max(1, std::min(total, kMaxVisible));
    const int pw = std::min(740, w - 28);
    const int ph = 132 + visible * 48;
    const int px = (w - pw) / 2;
    const int py = (h - ph) / 2;
    const bool narrow = (pw < 560);
    drawPanel(g, { px, py, pw, ph }, true);

    const std::string title = (returnToSettingsFromSubmenu_ ? "< SUBTITLES (" : "SUBTITLES (") +
        std::to_string(std::max(0, total - 1)) + ")";
    BitmapFont::drawText(g, title, px + 18, py + 20, narrow ? 2 : 3, 229, 9, 20);

    std::string subInfo = showSubtitles_
        ? ("SUBS: ON  |  " + std::string(subtitles::encodingDisplayName(selectedSubEncoding_)))
        : "SUBS: OFF  (TAP TRACK TO ENABLE)";
    if (total > kMaxVisible) {
        subInfo += "  [" + std::to_string(subtitleOverlayScroll_ + 1) + "-" +
            std::to_string(std::min(total, subtitleOverlayScroll_ + kMaxVisible)) +
            "/" + std::to_string(total) + "]";
    }
    BitmapFont::drawText(
        g, truncateText(subInfo, static_cast<std::size_t>(std::max(20, (pw - 36) / 12))),
        px + 18, py + 52, 2, 156, 164, 178
    );

    const std::size_t rowChars = static_cast<std::size_t>(std::max(16, (pw - 64) / 12));
    int y = py + 84;
    for (int i = 0; i < visible && (subtitleOverlayScroll_ + i) < total; ++i) {
        const int idx = subtitleOverlayScroll_ + i;
        const auto& c = subtitleChoices_[static_cast<std::size_t>(idx)];
        const bool focused = (subtitleOverlayIndex_ == idx);
        drawPanel(g, { px + 18, y, pw - 36, 40 }, focused, focused);
        const bool active =
            (c.kind == SubtitleChoice::Kind::ExternalSidecar &&
             activeExtSub_.has_value() && activeExtSub_->sourceUri == c.uri) ||
            (c.kind == SubtitleChoice::Kind::EmbeddedTrack && !activeExtSub_.has_value() &&
             ((engine_ && engine_->currentEmbeddedSubtitleTrack() == c.embeddedTrackId) ||
              selectedEmbeddedSubTrackId_ == c.embeddedTrackId));
        const std::string label = (active ? "* " : "  ") + c.label;
        BitmapFont::drawText(g, truncateText(label, rowChars), px + 30, y + 13, 2, 245, 247, 250);
        y += 48;
    }

    const char* footer = narrow
        ? "TAP TO SELECT   |   TAP HEADER/BACK: RETURN"
        : (returnToSettingsFromSubmenu_
            ? "UP/DOWN: CHOOSE SUBTITLE   |   OK: SELECT   |   LEFT/BACK: SETTINGS"
            : "UP/DOWN: CHOOSE SUBTITLE   |   OK: SELECT   |   BACK: CLOSE");
    BitmapFont::drawTextCentered(
        g,
        truncateText(footer, static_cast<std::size_t>(std::max(20, (pw - 24) / 12))),
        px + pw / 2,
        py + ph - 26,
        2,
        156,
        164,
        178
    );
}

void MovieBlastApp::renderAudioOverlay(kit2d::Graphics& g, int w, int h) {
    const auto tracks = selectableAudioTracks();
    const int curTrack = engine_ ? engine_->currentAudioTrack() : -1;
    const int total = static_cast<int>(tracks.size());
    constexpr int kMaxVisible = 7;
    const int visible = std::max(1, std::min(total, kMaxVisible));
    const int pw = std::min(700, w - 28);
    const int ph = 132 + visible * 48;
    const int px = (w - pw) / 2;
    const int py = (h - ph) / 2;
    const bool narrow = (pw < 560);
    drawPanel(g, { px, py, pw, ph }, true);

    const std::string title = (returnToSettingsFromSubmenu_ ? "< AUDIO (" : "AUDIO (") +
        std::to_string(total) + ")";
    BitmapFont::drawText(g, title, px + 18, py + 20, narrow ? 2 : 3, 229, 9, 20);

    std::string subInfo = "ACTIVE: " + truncateText(activeAudioSummary(), narrow ? 22u : 42u);
    if (total > kMaxVisible) {
        subInfo += "  [" + std::to_string(audioOverlayScroll_ + 1) + "-" +
            std::to_string(std::min(total, audioOverlayScroll_ + kMaxVisible)) +
            "/" + std::to_string(total) + "]";
    }
    BitmapFont::drawText(
        g, truncateText(subInfo, static_cast<std::size_t>(std::max(20, (pw - 36) / 12))),
        px + 18, py + 52, 2, 156, 164, 178
    );

    const std::size_t rowChars = static_cast<std::size_t>(std::max(16, (pw - 64) / 12));
    int y = py + 84;
    if (tracks.empty()) {
        BitmapFont::drawText(g, "NO AUDIO STREAMS AVAILABLE", px + 30, y + 10, 2, 156, 164, 178);
    } else {
        for (int i = 0; i < visible && (audioOverlayScroll_ + i) < total; ++i) {
            const int idx = audioOverlayScroll_ + i;
            const auto& tr = tracks[static_cast<std::size_t>(idx)];
            const bool focused = (idx == audioOverlayIndex_);
            drawPanel(g, { px + 18, y, pw - 36, 40 }, focused, focused);
            const std::string label = (tr.id == curTrack ? "* " : "  ") + tr.name;
            BitmapFont::drawText(g, truncateText(label, rowChars), px + 30, y + 13, 2, 245, 247, 250);
            y += 48;
        }
    }

    const char* footer = narrow
        ? "TAP TO SELECT   |   TAP HEADER/BACK: RETURN"
        : (returnToSettingsFromSubmenu_
            ? "UP/DOWN: CHOOSE AUDIO STREAM   |   OK: SELECT   |   LEFT/BACK: SETTINGS"
            : "UP/DOWN: CHOOSE AUDIO STREAM   |   OK: SELECT   |   BACK: CLOSE");
    BitmapFont::drawTextCentered(
        g,
        truncateText(footer, static_cast<std::size_t>(std::max(20, (pw - 24) / 12))),
        px + pw / 2,
        py + ph - 26,
        2,
        156,
        164,
        178
    );
}

} // namespace movieblast::ui
