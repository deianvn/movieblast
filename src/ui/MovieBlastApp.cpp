#include "ui/MovieBlastApp.hpp"
#include "media/MockMediaEngine.hpp"
#if MOVIEBLAST_HAS_LIBVLC
#include "media/VlcMediaEngine.hpp"
#endif
#include "subtitles/SubtitleRenderer.hpp"
#include "ui/BitmapFont.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <ctime>

namespace movieblast::ui {
namespace {

constexpr int kUiWidth = 1280;
constexpr int kUiHeight = 720;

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
    return kitfs::ui::truncateUtf8(text, maxChars);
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
    std::unique_ptr<char, decltype(&SDL_free)> raw {
        SDL_GetPrefPath("movieblast", "movieblast"),
        SDL_free
    };
    if (raw && raw.get()[0] != '\0') {
        return std::filesystem::path { raw.get() };
    }
    return std::filesystem::current_path() / "movieblast-data";
}

} // namespace

MovieBlastApp::MovieBlastApp() = default;

MovieBlastApp::~MovieBlastApp() {
    shutdown();
}

kitfs::ui::BrowserController* MovieBlastApp::browserController() noexcept {
    return browserView_ ? &browserView_->controller() : nullptr;
}

bool MovieBlastApp::initialize(const LaunchOptions& options, std::string* errorOut) {
    options_ = options;

    platform::PlatformConfig pcfg;
    pcfg.windowTitle = "MovieBlast";
    pcfg.width = kUiWidth;
    pcfg.height = kUiHeight;
    pcfg.fullscreen = options.fullscreen;
    pcfg.hidden = options.hidden;
    if (!platform_.initialize(pcfg, errorOut)) {
        return false;
    }

    const auto dataDir = options.dataDirOverride.empty()
        ? resolveDefaultDataDir()
        : options.dataDirOverride;
    config_ = std::make_unique<core::PlayerConfig>(dataDir);
    config_->load();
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

    browserView_ = std::make_unique<kitfs::ui::BrowserView>(fileSystem_, makeCinemaTheme());
    browserView_->prepare();
    browserView_->controller().setHeaderTitle("MOVIEBLAST");
    browserView_->controller().setAddSourceLabel("Add SMB / WebDAVS / FTP / Local Source");
    browserView_->controller().setAutoDiscoveryEnabled(true);
    browserView_->controller().setAsyncOperationsEnabled(!options.hidden);
    browserView_->controller().setCallbacks({
        .onOpenFile = [this](kitfs::Resource resource) {
            handleBrowserFileOpened(std::move(resource));
        },
        .onRequestAddSource = [this]() {
            openAddSourceModal();
        },
        .onDiscoveredServerOpened = [this](const kitfs::DiscoveredServer& srv) {
            statusBanner_ = "CONNECTED TO LAN SERVER: " + srv.name;
            statusBannerTimer_ = 2.5f;
        },
        .onRequestClose = [this]() {
            if (browserMode_ == BrowserModeKind::PickSubtitle && activeVideo_.valid()) {
                browserMode_ = BrowserModeKind::PickVideo;
                screen_ = AppScreen::Player;
            } else {
                running_ = false;
            }
        },
        .onCopyPathToClipboard = [](const std::string& path) -> bool {
            return SDL_SetClipboardText(path.c_str());
        }
    });
    browserView_->controller().openSourcesRoot();

#if MOVIEBLAST_HAS_LIBVLC
    if (!options.useMockEngine) {
        auto vlc = std::make_unique<media::VlcMediaEngine>();
        if (vlc->isInitialized()) {
            engine_ = std::move(vlc);
        }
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

    if (!options.initialMediaUriOrPath.empty()) {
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
    if (const char* home = std::getenv("HOME"); home && home[0] != '\0' &&
        std::filesystem::exists(home, ec)) {
        kitfs::MountConfig m;
        m.id = "local_home";
        m.label = "Home Folder";
        m.rootUri = kitfs::Uri::fromLocalPath(home).toString(false);
        (void)fileSystem_.addMount(std::move(m));
    }
    {
        kitfs::MountConfig m;
        m.id = "local_root";
        m.label = "Local Disk (/)";
        m.rootUri = kitfs::Uri::fromLocalPath("/").toString(false);
        (void)fileSystem_.addMount(std::move(m));
    }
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
        const auto& ctrl = browserView_->controller();
        if (ctrl.focusPane() == kitfs::ui::FocusPane::CredentialsModal &&
            ctrl.credentialsDialog().has_value() &&
            !ctrl.credentialsDialog()->oskOpen) {
            const auto f = ctrl.credentialsDialog()->focusedField;
            return f == kitfs::ui::CredentialsDialogState::Field::Username ||
                f == kitfs::ui::CredentialsDialogState::Field::Password ||
                f == kitfs::ui::CredentialsDialogState::Field::Domain;
        }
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

        const auto events = platform_.pollEvents(isTextEntryActive());
        if (events.quitRequested) {
            running_ = false;
            break;
        }
        if (events.focusLost) {
            seekGate_.releaseAll();
        }
        if (events.anyActivity && screen_ == AppScreen::Player) {
            hudVisibleTimer_ = 3.2f;
        }

        if (screen_ == AppScreen::Browser) {
            if (addSourceModal_.open) {
                for (char ch : events.typedChars) dispatchTextChar(ch);
                if (events.backspacePressed) dispatchBackspace();
                for (const auto& ptr : events.pointerEvents) handleAddSourcePointer(ptr);
            } else if (browserView_) {
                for (char ch : events.typedChars) browserView_->controller().handleTextInput(ch);
                if (events.backspacePressed) browserView_->controller().handleTextBackspace();
                for (const auto& t : events.touchEvents) {
                    kitfs::ui::TouchPhase phase = kitfs::ui::TouchPhase::Down;
                    switch (t.phase) {
                    case platform::TouchEventPhase::Down: phase = kitfs::ui::TouchPhase::Down; break;
                    case platform::TouchEventPhase::Move: phase = kitfs::ui::TouchPhase::Move; break;
                    case platform::TouchEventPhase::Up: phase = kitfs::ui::TouchPhase::Up; break;
                    case platform::TouchEventPhase::Cancel: phase = kitfs::ui::TouchPhase::Cancel; break;
                    }
                    browserView_->handleTouchInput(phase, t.x, t.y, &uiViewport_);
                }
                for (const auto& ptr : events.pointerEvents) {
                    if (handleBrowserEncodingPillClick(ptr)) continue;
                    browserView_->handlePointerInput(
                        ptr.x, ptr.y, ptr.leftClick, ptr.rightClick, ptr.scrollY, &uiViewport_
                    );
                }
            }
            for (const auto cmd : events.commands) {
                dispatchCommand(cmd);
            }
        } else {
            // Player screen: route physical seek edges through zero-overshoot SeekRepeatGate!
            if (overlay_ == PlayerOverlay::None) {
                for (const auto& edge : events.seekEdges) {
                    dispatchSeekEdge(edge.direction, edge.pressed);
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
            for (const auto& ptr : events.pointerEvents) {
                handlePlayerPointer(ptr);
            }
        }

        tickFrame(dt);
        renderFrame();

        ++frames;
        if (options_.headlessFrames > 0 && frames >= options_.headlessFrames) {
            running_ = false;
        } else {
            SDL_Delay(16);
        }
    }

    shutdown();
    return 0;
}

void MovieBlastApp::shutdown() {
    seekGate_.releaseAll();
    if (thumbnails_) {
        thumbnails_->stop();
    }
    if (engine_) {
        if (activeVideo_.valid()) {
            const std::int64_t pos = engine_->currentTimeMs();
            const std::int64_t dur = engine_->durationMs();
            if (dur > 0 && pos > 10000 && pos < dur - 15000) {
                config_->setResumePositionMs(activeVideo_.uriString(), pos);
            } else if (dur > 0 && pos >= dur - 15000) {
                config_->clearResumePosition(activeVideo_.uriString());
            }
        }
        engine_->close();
    }
    if (config_) {
        config_->save();
    }
    browserView_.reset();
    fileSystem_.disconnectAll();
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

    if (screen_ == AppScreen::Browser) {
        if (browserView_) {
            browserView_->tick(dtSeconds);
        }
        return;
    }

    // Player frame update
    if (overlay_ == PlayerOverlay::None) {
        const auto tickRes = seekGate_.tickWithAutoCommit(dtSeconds, seek_);
        if (tickRes.stepped) {
            hudVisibleTimer_ = 3.2f;
            if (thumbnails_) {
                thumbnails_->requestPrioritySegments(seek_.priorityThumbnailSegments(3));
            }
        }
        if (tickRes.autoCommittedMs.has_value() && engine_) {
            engine_->seekToMs(*tickRes.autoCommittedMs);
            engine_->play();
            lastRenderedSubtitleText_.clear();
            hudVisibleTimer_ = 2.0f;
        }
    }

    if (engine_) {
        applyPendingMediaTracks();

        const std::int64_t curMs = engine_->currentTimeMs();
        const std::int64_t durMs = engine_->durationMs();
        seek_.setPlaybackProgress(curMs, durMs);
        if (thumbnails_ && durMs > 0) {
            thumbnails_->updateDuration(durMs);
        }

        if (engine_->videoBuffer().copyLatest(scratchVideoFrame_, lastVideoFrameIndex_)) {
            platform_.uploadVideoFrame(scratchVideoFrame_);
        }

        if (hudVisibleTimer_ > 0.0f &&
            !seek_.isScrubbing() &&
            overlay_ == PlayerOverlay::None &&
            engine_->state() == media::PlaybackState::Playing) {
            hudVisibleTimer_ = std::max(0.0f, hudVisibleTimer_ - dtSeconds);
        }

        updateActiveSubtitleTexture();
        if (seek_.isScrubbing()) {
            updateThumbnailTextureForActiveSegment();
        }
    }
}

void MovieBlastApp::openBrowser(BrowserModeKind mode) {
    browserMode_ = mode;
    addSourceModal_.open = false;
    addSourceModal_.oskOpen = false;
    seekGate_.releaseAll();
    if (browserView_) {
        auto& ctrl = browserView_->controller();
        ctrl.setMode(kitfs::ui::BrowserMode::BrowseFiles);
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

bool MovieBlastApp::openVideoResource(kitfs::Resource resource) {
    if (!engine_ || !resource.valid()) {
        return false;
    }

    seekGate_.releaseAll();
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

    std::string err;
    if (!engine_->openResource(resource, &err)) {
        statusBanner_ = "PLAYBACK ERROR: " + err;
        statusBannerTimer_ = 4.5f;
        return false;
    }

    // Internal/embedded subtitles start disabled by default unless restored from per-movie prefs.
    engine_->setEmbeddedSubtitleTrack(-1);

    activeVideo_ = resource;
    activeVideoTitle_ = resource.displayName();
    activeVideoProtocol_ = resource.uri().protocol();

    const std::int64_t initialDur = engine_->durationMs();
    std::int64_t resumePos = 0;
    if (auto saved = config_->resumePositionMs(resource.uriString()); saved.has_value()) {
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
        thumbnails_->requestPrioritySegments(seek_.priorityThumbnailSegments(3));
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
    if (!config_ || !activeVideo_.valid()) return;
    core::MovieMediaPrefs prefs = config_->moviePrefs(activeVideo_.uriString()).value_or(core::MovieMediaPrefs {});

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

    config_->setMoviePrefs(activeVideo_.uriString(), std::move(prefs));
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
    if (activeVideo_.valid()) {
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
    seekGate_.releaseAll();
    if (thumbnails_) {
        thumbnails_->stop();
    }
    if (engine_ && activeVideo_.valid()) {
        const std::int64_t pos = engine_->currentTimeMs();
        const std::int64_t dur = engine_->durationMs();
        if (dur > 0 && pos > 10000 && pos < dur - 15000) {
            config_->setResumePositionMs(activeVideo_.uriString(), pos);
        } else if (dur > 0 && pos >= dur - 15000) {
            config_->clearResumePosition(activeVideo_.uriString());
        }
        config_->save();
    }
    if (engine_) {
        engine_->close();
    }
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

void MovieBlastApp::handleAddSourcePointer(const platform::PointerEvent& ptr) {
    if (!addSourceModal_.open || !ptr.leftClick) return;
    const auto outSize = platform_.outputSize();
    const int w = outSize.x > 0 ? outSize.x : kUiWidth;
    const int h = outSize.y > 0 ? outSize.y : kUiHeight;
    const auto& proto = kSourceProtos[static_cast<std::size_t>(addSourceModal_.protocolIndex)];
    const int fieldRows = proto.isRemote ? (proto.isSmb ? 8 : 7) : 3;
    const int mw = 820;
    const int baseH = 160 + fieldRows * 44;
    const int mh = addSourceModal_.oskOpen ? (baseH + 186) : baseH;
    const int mx = (w - mw) / 2;
    const int my = std::max(16, (h - mh) / 2);

    const auto fields = visibleAddSourceFields();
    int fy = my + 84;
    for (auto f : fields) {
        if (f == AddSourceModalState::Field::Submit || f == AddSourceModalState::Field::Cancel) continue;
        if (pointInRect(ptr.x, ptr.y, { mx + 220, fy, mw - 248, 36 })) {
            addSourceModal_.focusedField = f;
            addSourceModal_.oskOpen = false;
            if (f == AddSourceModalState::Field::Protocol) {
                const int pCount = static_cast<int>(kSourceProtos.size());
                addSourceModal_.protocolIndex = (addSourceModal_.protocolIndex + 1) % pCount;
            } else if (f == AddSourceModalState::Field::SaveCredentials) {
                addSourceModal_.saveCredentials = !addSourceModal_.saveCredentials;
            } else if (f == AddSourceModalState::Field::FilenameEncoding) {
                const int eCount = static_cast<int>(kitfs::supportedTextEncodings().size()) + 1;
                addSourceModal_.filenameEncodingIndex =
                    (addSourceModal_.filenameEncodingIndex + 1) % eCount;
            }
            return;
        }
        fy += 44;
    }

    const int btnY = fy + 10;
    const int btnW = (mw - 76) / 2;
    if (pointInRect(ptr.x, ptr.y, { mx + 28, btnY, btnW, 44 })) {
        submitAddSourceModal();
        return;
    }
    if (pointInRect(ptr.x, ptr.y, { mx + 48 + btnW, btnY, btnW, 44 })) {
        addSourceModal_.open = false;
        addSourceModal_.oskOpen = false;
        return;
    }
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

void MovieBlastApp::dispatchSeekEdge(int direction, bool pressed) {
    if (screen_ != AppScreen::Player || overlay_ != PlayerOverlay::None) {
        return;
    }
    hudVisibleTimer_ = 3.2f;
    if (seekGate_.onPhysicalDirection(direction, pressed, seek_)) {
        if (thumbnails_) {
            thumbnails_->requestPrioritySegments(seek_.priorityThumbnailSegments(3));
        }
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
            // Instant commit when explicitly pressing OK/Enter while scrubbing.
            if (auto targetMs = seek_.commitSeek(); targetMs.has_value() && engine_) {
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
            seekGate_.releaseAll();
            seek_.cancelScrub();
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
    constexpr int kRows = 5;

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

void MovieBlastApp::handlePlayerPointer(const platform::PointerEvent& ptr) {
    const auto outSize = platform_.outputSize();
    const int w = outSize.x > 0 ? outSize.x : kUiWidth;
    const int h = outSize.y > 0 ? outSize.y : kUiHeight;

    if (ptr.scrollY != 0 && overlay_ != PlayerOverlay::None) {
        handlePlayerCommand(ptr.scrollY > 0 ? platform::UiCommand::Up : platform::UiCommand::Down);
        return;
    }
    if (!ptr.leftClick) return;

    if (overlay_ == PlayerOverlay::Settings) {
        constexpr int kRows = 5;
        const int pw = 740;
        const int ph = 132 + kRows * 52;
        const int px = (w - pw) / 2;
        const int py = (h - ph) / 2;
        if (!pointInRect(ptr.x, ptr.y, { px, py, pw, ph })) {
            overlay_ = PlayerOverlay::None;
            return;
        }
        for (int i = 0; i < kRows; ++i) {
            const int ry = py + 84 + i * 52;
            if (pointInRect(ptr.x, ptr.y, { px + 24, ry, pw - 48, 44 })) {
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
        const int pw = 740;
        const int ph = 132 + visible * 48;
        const int px = (w - pw) / 2;
        const int py = (h - ph) / 2;
        if (!pointInRect(ptr.x, ptr.y, { px, py, pw, ph })) {
            overlay_ = returnToSettingsFromSubmenu_ ? PlayerOverlay::Settings : PlayerOverlay::None;
            return;
        }
        for (int i = 0; i < visible && (subtitleOverlayScroll_ + i) < total; ++i) {
            const int ry = py + 84 + i * 48;
            if (pointInRect(ptr.x, ptr.y, { px + 24, ry, pw - 48, 40 })) {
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
        const int pw = 700;
        const int ph = 132 + visible * 48;
        const int px = (w - pw) / 2;
        const int py = (h - ph) / 2;
        if (!pointInRect(ptr.x, ptr.y, { px, py, pw, ph })) {
            overlay_ = returnToSettingsFromSubmenu_ ? PlayerOverlay::Settings : PlayerOverlay::None;
            return;
        }
        for (int i = 0; i < visible && (audioOverlayScroll_ + i) < total; ++i) {
            const int ry = py + 84 + i * 48;
            if (pointInRect(ptr.x, ptr.y, { px + 24, ry, pw - 48, 40 })) {
                audioOverlayIndex_ = audioOverlayScroll_ + i;
                handleAudioOverlayCommand(platform::UiCommand::Confirm);
                return;
            }
        }
        return;
    }

    // Clicking on the timeline bar snaps cleanly to that 10-second segment and auto-commits after a brief preview!
    const int barX = 64;
    const int barW = w - 128;
    const int barY = h - 98;
    if (pointInRect(ptr.x, ptr.y, { barX, barY - 18, barW, 44 })) {
        const float frac = std::clamp((ptr.x - static_cast<float>(barX)) / static_cast<float>(barW), 0.0f, 1.0f);
        const int seg = static_cast<int>(frac * static_cast<float>(std::max(1, seek_.totalSegments() - 1)));
        if (seek_.isScrubbing() && seg == seek_.targetSegment()) {
            dispatchCommand(platform::UiCommand::Confirm);
        } else {
            seek_.selectSegment(seg);
            seekGate_.armAutoCommit();
            if (thumbnails_) {
                thumbnails_->requestPrioritySegments(seek_.priorityThumbnailSegments(3));
            }
        }
    }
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
    if (text == lastRenderedSubtitleText_) {
        return;
    }
    lastRenderedSubtitleText_ = text;
    if (text.empty()) {
        platform_.clearSubtitle();
        return;
    }
    const auto outSize = platform_.outputSize();
    const int maxW = std::max(320, (outSize.x > 0 ? outSize.x : kUiWidth) - 160);
    const auto bmp = subtitles::renderSubtitleUtf8(text, maxW, 38.0f);
    platform_.uploadSubtitle(bmp);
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
    const auto outSize = platform_.outputSize();
    const int w = outSize.x > 0 ? outSize.x : kUiWidth;
    const int h = outSize.y > 0 ? outSize.y : kUiHeight;
    uiViewport_.update(w, h);

    g.setColor(0, 0, 0, 255);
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
        const int bw = std::min(w - 96, BitmapFont::measureWidth(statusBanner_, 2) + 40);
        const int bx = (w - bw) / 2;
        g.setColor(16, 18, 26, 230);
        g.fillRect({ bx, 20, bw, 38 });
        g.setColor(229, 9, 20, 255);
        g.drawRect({ bx, 20, bw, 38 });
        BitmapFont::drawTextCentered(g, truncateText(statusBanner_, 80), w / 2, 32, 2, 245, 247, 250);
    }

    g.present();
}

bool MovieBlastApp::handleBrowserEncodingPillClick(const platform::PointerEvent& ptr) {
    if (!ptr.leftClick || !browserView_ || addSourceModal_.open) return false;
    const auto& ctrl = browserView_->controller();
    if (ctrl.isBusy() || ctrl.focusPane() == kitfs::ui::FocusPane::CredentialsModal) return false;

    const auto outSize = platform_.outputSize();
    const int w = outSize.x > 0 ? outSize.x : kUiWidth;
    const kit2d::Rect pill { w - 274, 46, 250, 28 };
    if (pointInRect(ptr.x, ptr.y, pill)) {
        cycleFilenameEncoding(+1);
        return true;
    }
    return false;
}

void MovieBlastApp::renderBrowser(kit2d::Graphics& g, int w, int) {
    if (!browserView_) return;
    spriteBatch_.setProjection(uiViewport_.getProjection());
    spriteBatch_.begin(g);
    browserView_->render(spriteBatch_, kit2d::Rect { 0, 0, kUiWidth, kUiHeight });
    spriteBatch_.end();

    // Subtle clickable pill showing active KitFS default filename encoding (press E or click to cycle).
    if (!addSourceModal_.open) {
        const auto& ctrl = browserView_->controller();
        if (!ctrl.isBusy() && ctrl.focusPane() != kitfs::ui::FocusPane::CredentialsModal) {
            std::string keyUpper(kitfs::textEncodingKey(selectedFsEncoding_));
            std::transform(keyUpper.begin(), keyUpper.end(), keyUpper.begin(), [](unsigned char c) {
                return static_cast<char>(std::toupper(c));
            });
            const std::string pillText = "ENC: " + keyUpper + " [E]";
            const kit2d::Rect pill { w - 274, 46, 250, 28 };
            g.setColor(26, 30, 42, 235);
            g.fillRect(pill);
            g.setColor(selectedFsEncoding_ == kitfs::TextEncoding::Auto ? 66 : 229,
                       selectedFsEncoding_ == kitfs::TextEncoding::Auto ? 74 : 9,
                       selectedFsEncoding_ == kitfs::TextEncoding::Auto ? 92 : 20,
                       255);
            g.drawRect(pill);
            BitmapFont::drawTextCentered(
                g, pillText, pill.x + pill.width / 2, pill.y + 7, 2, 245, 247, 250
            );
        }
    }
}

void MovieBlastApp::renderAddSourceModal(kit2d::Graphics& g, int w, int h) {
    g.setColor(0, 0, 0, 205);
    g.fillRect({ 0, 0, w, h });

    const auto& proto = kSourceProtos[static_cast<std::size_t>(addSourceModal_.protocolIndex)];
    const int fieldRows = proto.isRemote ? (proto.isSmb ? 8 : 7) : 3;
    const int mw = 820;
    const int baseH = 160 + fieldRows * 44;
    const int mh = addSourceModal_.oskOpen ? (baseH + 186) : baseH;
    const int mx = (w - mw) / 2;
    const int my = std::max(16, (h - mh) / 2);
    drawPanel(g, { mx, my, mw, mh }, true);

    BitmapFont::drawText(g, "ADD SMB / WEBDAVS / FTP / LOCAL SOURCE", mx + 28, my + 18, 3, 229, 9, 20);
    BitmapFont::drawText(
        g,
        "TYPE DIRECTLY OR PRESS OK FOR ON-SCREEN KEYBOARD (BLANK USER = GUEST/PROMPT)",
        mx + 28,
        my + 52,
        2,
        156,
        164,
        178
    );

    auto drawField = [&](int fy, const char* name, const std::string& val, bool isPlaceholder,
                         AddSourceModalState::Field field) {
        const bool focused = !addSourceModal_.oskOpen && addSourceModal_.focusedField == field;
        BitmapFont::drawText(g, name, mx + 28, fy + 10, 2, 186, 194, 208);
        const kit2d::Rect box { mx + 220, fy, mw - 248, 36 };
        drawPanel(g, box, focused);
        std::string display = val;
        if (focused && field != AddSourceModalState::Field::Protocol &&
            field != AddSourceModalState::Field::SaveCredentials &&
            field != AddSourceModalState::Field::FilenameEncoding) {
            display = isPlaceholder ? "_" : (display + "_");
        }
        const std::uint8_t c = (isPlaceholder && !focused) ? 136 : 245;
        BitmapFont::drawText(g, truncateText(display, 44), box.x + 12, box.y + 11, 2, c, c, c);
    };

    int fy = my + 84;
    drawField(fy, "PROTOCOL", std::string("< ") + proto.displayName + " >", false, AddSourceModalState::Field::Protocol);
    fy += 44;
    drawField(fy, "LABEL (OPT)", addSourceModal_.label.empty() ? "MOVIE NAS" : addSourceModal_.label, addSourceModal_.label.empty(), AddSourceModalState::Field::Label);
    fy += 44;
    drawField(fy, proto.isSmb ? "SERVER/SHARE" : (proto.isRemote ? "HOST / PATH" : "LOCAL PATH"),
        addSourceModal_.location.empty() ? proto.placeholder : addSourceModal_.location,
        addSourceModal_.location.empty(), AddSourceModalState::Field::Location);
    fy += 44;

    if (proto.isRemote) {
        drawField(fy, "USER (OPT)", addSourceModal_.username.empty() ? "(GUEST OR PROMPT)" : addSourceModal_.username,
            addSourceModal_.username.empty(), AddSourceModalState::Field::Username);
        fy += 44;
        const std::string masked(addSourceModal_.password.size(), '*');
        drawField(fy, "PASS (OPT)", masked.empty() ? "(OPTIONAL)" : masked, masked.empty(), AddSourceModalState::Field::Password);
        fy += 44;
        if (proto.isSmb) {
            drawField(fy, "DOMAIN (OPT)", addSourceModal_.domain.empty() ? "(OPTIONAL WORKGROUP)" : addSourceModal_.domain,
                addSourceModal_.domain.empty(), AddSourceModalState::Field::Domain);
            fy += 44;
        }
        drawField(
            fy,
            "SAVE LOGIN",
            addSourceModal_.saveCredentials ? "[ON]  AUTO-RECONNECT NEXT LAUNCH" : "[OFF] SESSION ONLY",
            false,
            AddSourceModalState::Field::SaveCredentials
        );
        fy += 44;
        std::string encVal;
        if (addSourceModal_.filenameEncodingIndex == 0) {
            encVal = "< APP DEFAULT (" + std::string(kitfs::textEncodingDisplayName(selectedFsEncoding_)) + ") >";
        } else {
            const auto& encs = kitfs::supportedTextEncodings();
            const std::size_t idx = static_cast<std::size_t>(addSourceModal_.filenameEncodingIndex - 1);
            encVal = "< " + std::string(kitfs::textEncodingDisplayName(
                idx < encs.size() ? encs[idx].encoding : kitfs::TextEncoding::Auto
            )) + " >";
        }
        drawField(fy, "FILENAME ENC", encVal, false, AddSourceModalState::Field::FilenameEncoding);
        fy += 44;
    }

    const int btnY = fy + 10;
    const int btnW = (mw - 76) / 2;
    const bool subFocus = !addSourceModal_.oskOpen && addSourceModal_.focusedField == AddSourceModalState::Field::Submit;
    const bool canFocus = !addSourceModal_.oskOpen && addSourceModal_.focusedField == AddSourceModalState::Field::Cancel;
    drawPanel(g, { mx + 28, btnY, btnW, 44 }, subFocus, subFocus);
    BitmapFont::drawTextCentered(g, "ADD & BROWSE", mx + 28 + btnW / 2, btnY + 14, 2, 245, 247, 250);
    drawPanel(g, { mx + 48 + btnW, btnY, btnW, 44 }, canFocus);
    BitmapFont::drawTextCentered(g, "CANCEL", mx + 48 + btnW + btnW / 2, btnY + 14, 2, 245, 247, 250);

    if (addSourceModal_.oskOpen) {
        const auto& rows = kitfs::ui::BrowserController::oskRows(addSourceModal_.oskUpper);
        const int oskY = btnY + 56;
        const int keyH = 30;
        const int keyGap = 4;
        for (int r = 0; r < static_cast<int>(rows.size()); ++r) {
            const auto& rowStr = rows[static_cast<std::size_t>(r)];
            const int cols = static_cast<int>(rowStr.size());
            const int keyW = (mw - 56 - keyGap * (cols - 1)) / cols;
            for (int c = 0; c < cols; ++c) {
                const bool kf = (addSourceModal_.oskRow == r && addSourceModal_.oskCol == c);
                const kit2d::Rect kr { mx + 28 + c * (keyW + keyGap), oskY + r * (keyH + keyGap), keyW, keyH };
                drawPanel(g, kr, kf, kf);
                BitmapFont::drawTextCentered(g, std::string(1, rowStr[static_cast<std::size_t>(c)]), kr.x + kr.width / 2, kr.y + 8, 2, 245, 247, 250);
            }
        }
        constexpr std::array<const char*, 4> utils { "SHIFT", "SPACE", "BKSP", "DONE" };
        const int utilRow = static_cast<int>(rows.size());
        const int utilW = (mw - 56 - keyGap * 3) / 4;
        const int utilY = oskY + utilRow * (keyH + keyGap);
        for (int c = 0; c < 4; ++c) {
            const bool kf = (addSourceModal_.oskRow == utilRow && addSourceModal_.oskCol == c);
            const kit2d::Rect kr { mx + 28 + c * (utilW + keyGap), utilY, utilW, keyH };
            drawPanel(g, kr, kf, kf);
            BitmapFont::drawTextCentered(g, utils[static_cast<std::size_t>(c)], kr.x + kr.width / 2, utilY + 8, 2, 245, 247, 250);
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
    } else {
        BitmapFont::drawTextCentered(g, "LOADING STREAM...", w / 2, h / 2 - 14, 3, 186, 194, 208);
    }

    const bool hudVisible = hudVisibleTimer_ > 0.0f ||
        seek_.isScrubbing() ||
        overlay_ != PlayerOverlay::None ||
        (engine_ && engine_->state() == media::PlaybackState::Paused);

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
    // Subtle top bar
    g.setColor(8, 10, 15, 185);
    g.fillRect({ 0, 0, w, 68 });
    const std::string badge(kitfs::protocolBadge(activeVideoProtocol_));
    const int badgeW = BitmapFont::measureWidth(badge, 2) + 18;
    g.setColor(229, 9, 20, 235);
    g.fillRect({ 48, 20, badgeW, 28 });
    BitmapFont::drawText(g, badge, 57, 27, 2, 245, 247, 250);

    BitmapFont::drawText(
        g,
        truncateText(activeVideoTitle_, 56),
        62 + badgeW,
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

    std::string rightStatus;
    if (seek_.isScrubbing()) {
        if (seekGate_.isAnyHeld()) {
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
        BitmapFont::drawText(g, rightStatus, w - 48 - rw, 26, 2, 186, 194, 208);
    }

    // Subtle bottom HUD bar
    g.setColor(8, 10, 15, 205);
    g.fillRect({ 0, h - 134, w, 134 });

    const int barX = 64;
    const int barW = w - 128;
    const int barY = h - 86;
    const int barH = 10;

    // Track background
    g.setColor(64, 70, 84, 230);
    g.fillRect({ barX, barY, barW, barH });

    // Played progress in Netflix crimson
    const int playedW = static_cast<int>(seek_.playbackFraction() * static_cast<float>(barW));
    g.setColor(229, 9, 20, 255);
    g.fillRect({ barX, barY, playedW, barH });

    // Subtle 10-second segment ticks (draw up to ~120 evenly spaced ticks so long films stay clean)
    const int totalSegs = seek_.totalSegments();
    const int tickStride = std::max(1, totalSegs / 120);
    g.setColor(18, 20, 26, 175);
    for (int s = tickStride; s < totalSegs; s += tickStride) {
        const float frac = static_cast<float>(s) / static_cast<float>(std::max(1, totalSegs - 1));
        const int tx = barX + static_cast<int>(frac * static_cast<float>(barW));
        g.fillRect({ tx, barY, 1, barH });
    }

    // Active playhead / scrub marker
    const float activeFrac = seek_.isScrubbing() ? seek_.targetFraction() : seek_.playbackFraction();
    const int markerX = barX + static_cast<int>(activeFrac * static_cast<float>(barW));
    g.setColor(245, 247, 250, 255);
    g.fillRect({ markerX - 4, barY - 6, 8, barH + 12 });

    // Floating 10-second preview thumbnail card whenever scrubbing!
    if (seek_.isScrubbing()) {
        const int cardW = 256;
        const int cardH = 186;
        const int cardX = std::clamp(markerX - cardW / 2, 40, w - cardW - 40);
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

        if (seekGate_.isAnyHeld() && seekGate_.currentStepSegments() > 1) {
            const std::string spd = (seekGate_.activeDirection() >= 0 ? ">> " : "<< ") +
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
    const char* hint = seek_.isScrubbing()
        ? "HOLD LEFT/RIGHT: ACCELERATE SEEK   |   RELEASE: JUMP AUTOMATICALLY   |   BACK: CANCEL"
        : "LEFT/RIGHT: 10S SEEK   |   OK: PAUSE   |   UP: SETTINGS (SUBS & AUDIO)   |   BACK: FILES";
    BitmapFont::drawTextCentered(g, hint, w / 2, h - 32, 2, 156, 164, 178);
}

void MovieBlastApp::renderSettingsOverlay(kit2d::Graphics& g, int w, int h) {
    constexpr int kRows = 5;
    const int pw = 740;
    const int ph = 132 + kRows * 52;
    const int px = (w - pw) / 2;
    const int py = (h - ph) / 2;
    drawPanel(g, { px, py, pw, ph }, true);

    BitmapFont::drawText(g, "PLAYBACK SETTINGS", px + 24, py + 20, 3, 229, 9, 20);
    BitmapFont::drawText(
        g,
        "TOGGLE SUBTITLES, PICK SUBTITLE OR AUDIO STREAMS, AND SWITCH LOCALE LIVE",
        px + 24,
        py + 54,
        2,
        156,
        164,
        178
    );

    const int subTrackCount = std::max(0, static_cast<int>(subtitleChoices_.size()) - 1);
    const int audioCount = static_cast<int>(selectableAudioTracks().size());

    struct MenuRow {
        std::string title;
        std::string value;
        bool highlightGreen { false };
    };
    const std::array<MenuRow, kRows> rows { {
        {
            "SHOW SUBTITLES",
            showSubtitles_ ? "[ ON ]" : "[ OFF ]",
            showSubtitles_
        },
        {
            "SUBTITLES (" + std::to_string(subTrackCount) + ")",
            truncateText(activeSubtitleSummary(), 28) + "  >",
            false
        },
        {
            "SUBTITLE ENCODING",
            "< " + std::string(subtitles::encodingDisplayName(selectedSubEncoding_)) + " >",
            false
        },
        {
            "AUDIO STREAMS (" + std::to_string(audioCount) + ")",
            truncateText(activeAudioSummary(), 28) + "  >",
            false
        },
        {
            "FILENAME ENCODING",
            "< " + std::string(kitfs::textEncodingDisplayName(selectedFsEncoding_)) + " >",
            false
        }
    } };

    int y = py + 84;
    for (int i = 0; i < kRows; ++i) {
        const bool focused = (settingsOverlayIndex_ == i);
        drawPanel(g, { px + 24, y, pw - 48, 44 }, focused, focused);
        BitmapFont::drawText(g, rows[static_cast<std::size_t>(i)].title, px + 38, y + 15, 2, 245, 247, 250);

        const std::string& val = rows[static_cast<std::size_t>(i)].value;
        const int vw = BitmapFont::measureWidth(val, 2);
        const bool greenVal = rows[static_cast<std::size_t>(i)].highlightGreen && !focused;
        BitmapFont::drawText(
            g,
            val,
            px + pw - 38 - vw,
            y + 15,
            2,
            greenVal ? 74 : 245,
            greenVal ? 222 : 247,
            greenVal ? 128 : 250
        );
        y += 52;
    }

    BitmapFont::drawTextCentered(
        g,
        "UP/DOWN: MOVE   |   OK/RIGHT: TOGGLE OR OPEN   |   LEFT/RIGHT: ENCODING   |   BACK: CLOSE",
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
    const int pw = 740;
    const int ph = 132 + visible * 48;
    const int px = (w - pw) / 2;
    const int py = (h - ph) / 2;
    drawPanel(g, { px, py, pw, ph }, true);

    const std::string title = (returnToSettingsFromSubmenu_ ? "< SUBTITLES (" : "SUBTITLES (") +
        std::to_string(std::max(0, total - 1)) + ")";
    BitmapFont::drawText(g, title, px + 24, py + 20, 3, 229, 9, 20);

    std::string subInfo = showSubtitles_
        ? ("SHOW SUBTITLES: ON  |  LOCALE: " + std::string(subtitles::encodingDisplayName(selectedSubEncoding_)))
        : "SHOW SUBTITLES: OFF  (SELECTING A TRACK TURNS SUBTITLES ON)";
    if (total > kMaxVisible) {
        subInfo += "  [" + std::to_string(subtitleOverlayScroll_ + 1) + "-" +
            std::to_string(std::min(total, subtitleOverlayScroll_ + kMaxVisible)) +
            "/" + std::to_string(total) + "]";
    }
    BitmapFont::drawText(g, truncateText(subInfo, 68), px + 24, py + 54, 2, 156, 164, 178);

    int y = py + 84;
    for (int i = 0; i < visible && (subtitleOverlayScroll_ + i) < total; ++i) {
        const int idx = subtitleOverlayScroll_ + i;
        const auto& c = subtitleChoices_[static_cast<std::size_t>(idx)];
        const bool focused = (subtitleOverlayIndex_ == idx);
        drawPanel(g, { px + 24, y, pw - 48, 40 }, focused, focused);
        const bool active =
            (c.kind == SubtitleChoice::Kind::ExternalSidecar &&
             activeExtSub_.has_value() && activeExtSub_->sourceUri == c.uri) ||
            (c.kind == SubtitleChoice::Kind::EmbeddedTrack && !activeExtSub_.has_value() &&
             ((engine_ && engine_->currentEmbeddedSubtitleTrack() == c.embeddedTrackId) ||
              selectedEmbeddedSubTrackId_ == c.embeddedTrackId));
        const std::string label = (active ? "* " : "  ") + c.label;
        BitmapFont::drawText(g, truncateText(label, 56), px + 38, y + 13, 2, 245, 247, 250);
        y += 48;
    }

    BitmapFont::drawTextCentered(
        g,
        returnToSettingsFromSubmenu_
            ? "UP/DOWN: CHOOSE SUBTITLE   |   OK: SELECT   |   LEFT/BACK: SETTINGS"
            : "UP/DOWN: CHOOSE SUBTITLE   |   OK: SELECT   |   BACK: CLOSE",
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
    const int pw = 700;
    const int ph = 132 + visible * 48;
    const int px = (w - pw) / 2;
    const int py = (h - ph) / 2;
    drawPanel(g, { px, py, pw, ph }, true);

    const std::string title = (returnToSettingsFromSubmenu_ ? "< AUDIO STREAMS (" : "AUDIO STREAMS (") +
        std::to_string(total) + ")";
    BitmapFont::drawText(g, title, px + 24, py + 20, 3, 229, 9, 20);

    std::string subInfo = "ACTIVE: " + truncateText(activeAudioSummary(), 42);
    if (total > kMaxVisible) {
        subInfo += "  [" + std::to_string(audioOverlayScroll_ + 1) + "-" +
            std::to_string(std::min(total, audioOverlayScroll_ + kMaxVisible)) +
            "/" + std::to_string(total) + "]";
    }
    BitmapFont::drawText(g, subInfo, px + 24, py + 54, 2, 156, 164, 178);

    int y = py + 84;
    if (tracks.empty()) {
        BitmapFont::drawText(g, "NO AUDIO STREAMS AVAILABLE", px + 38, y + 10, 2, 156, 164, 178);
    } else {
        for (int i = 0; i < visible && (audioOverlayScroll_ + i) < total; ++i) {
            const int idx = audioOverlayScroll_ + i;
            const auto& tr = tracks[static_cast<std::size_t>(idx)];
            const bool focused = (idx == audioOverlayIndex_);
            drawPanel(g, { px + 24, y, pw - 48, 40 }, focused, focused);
            const std::string label = (tr.id == curTrack ? "* " : "  ") + tr.name;
            BitmapFont::drawText(g, truncateText(label, 52), px + 38, y + 13, 2, 245, 247, 250);
            y += 48;
        }
    }

    BitmapFont::drawTextCentered(
        g,
        returnToSettingsFromSubmenu_
            ? "UP/DOWN: CHOOSE AUDIO STREAM   |   OK: SELECT   |   LEFT/BACK: SETTINGS"
            : "UP/DOWN: CHOOSE AUDIO STREAM   |   OK: SELECT   |   BACK: CLOSE",
        px + pw / 2,
        py + ph - 26,
        2,
        156,
        164,
        178
    );
}

} // namespace movieblast::ui
