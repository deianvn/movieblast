#pragma once

#include "core/LaunchHandoff.hpp"
#include "core/PlayerConfig.hpp"
#include "core/SegmentSeekController.hpp"
#include "media/MediaEngine.hpp"
#include "media/ThumbnailService.hpp"
#include "platform/AppPlatform.hpp"
#include "subtitles/CharsetConverter.hpp"
#include "subtitles/SubtitleParser.hpp"
#include "subtitles/SubtitleRenderer.hpp"

#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

#include <kit2d/scene/Viewport.hpp>
#include <kit2d/sprite/SpriteBatch.hpp>
#include <kitfs/kitfs.hpp>
#include <kitfs/ui/ui.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace movieblast::ui {

enum class AppScreen : std::uint8_t {
    Browser = 0,
    Player,
};

enum class PlayerOverlay : std::uint8_t {
    None = 0,
    Settings,
    Subtitles,
    Audio,
};

struct LaunchOptions {
    std::filesystem::path dataDirOverride;
    std::filesystem::path handoffFilePath;
    std::string initialMediaUriOrPath;
    std::string initialSubtitleUriOrPath;
    std::string initialSubtitleEncoding; // e.g. "cp1253", "utf-8", "auto"
    std::string initialFilenameEncoding; // e.g. "cp1251", "cp1253", "koi8-r", "auto"
    std::optional<core::LayoutPreference> layoutOverride;
    std::vector<std::pair<std::string, std::string>> initialMounts; // (label, uri)
    int windowWidthOverride { 0 };
    int windowHeightOverride { 0 };
    bool fullscreen { false };
    bool hidden { false };
    bool useMockEngine { false };
    std::function<std::unique_ptr<media::IMediaEngine>()> mediaEngineFactory;
    int headlessFrames { 0 };
};

class MovieBlastApp {
public:
    MovieBlastApp();
    ~MovieBlastApp();

    bool initialize(const LaunchOptions& options, std::string* errorOut = nullptr);
    int run();
    void shutdown();

    AppScreen currentScreen() const noexcept { return screen_; }
    PlayerOverlay activeOverlay() const noexcept { return overlay_; }
    const std::string& statusBanner() const noexcept { return statusBanner_; }

    // Accessors and test helpers
    kitfs::FileSystem& fileSystem() noexcept { return fileSystem_; }
    core::PlayerConfig& config() noexcept { return *config_; }
    core::SegmentSeekController& seekController() noexcept { return seek_; }
    core::SeekRepeatGate& seekRepeatGate() noexcept { return seekGate_; }
    media::IMediaEngine* mediaEngine() noexcept { return engine_.get(); }
    media::ThumbnailService& thumbnailService() noexcept { return *thumbnails_; }
    kitfs::ui::BrowserController* browserController() noexcept;
    kitfs::ui::BrowserView* browserView() noexcept { return browserView_.get(); }
    bool isPhoneLayout() const noexcept;
    core::LayoutPreference layoutPreference() const noexcept { return layoutPref_; }
    void setLayoutPreference(core::LayoutPreference pref);
    const std::optional<subtitles::SubtitleTrack>& activeExternalSubtitle() const noexcept {
        return activeExtSub_;
    }
    bool isAddSourceModalOpen() const noexcept { return addSourceModal_.open; }

    bool openVideoResource(kitfs::Resource resource, bool fromBeginning = false);
    bool openDirectStreamUrl(
        const std::string& streamUrl,
        const std::string& displayTitle,
        const std::string& canonicalMediaKey = {},
        kitfs::Protocol badgeProtocol = kitfs::Protocol::WebDav
    );
    bool applyLaunchHandoff(const core::LaunchHandoffRequest& request);
    const std::string& activeVideoTitle() const noexcept { return activeVideoTitle_; }
    const std::string& activeMediaKey() const noexcept { return activeMediaKey_; }
    bool loadExternalSubtitleResource(
        kitfs::Resource resource,
        std::optional<subtitles::SubtitleEncoding> encodingOverride = std::nullopt,
        bool enableDisplay = true,
        bool persistChoice = true
    );
    void setSubtitleEncoding(subtitles::SubtitleEncoding encoding);
    void setFilenameEncoding(kitfs::TextEncoding encoding);
    kitfs::TextEncoding filenameEncoding() const noexcept { return selectedFsEncoding_; }
    void setShowSubtitles(bool show);
    bool showSubtitles() const noexcept { return showSubtitles_; }
    void setPlaybackMode(core::PlaybackMode mode);
    core::PlaybackMode playbackMode() const noexcept { return selectedPlaybackMode_; }
    void setRemoteSeekMode(core::RemoteSeekMode mode);

    void dispatchCommand(platform::UiCommand cmd);
    void dispatchSeekEdge(int direction, bool pressed, bool discrete = false);
    void dispatchTouch(platform::TouchEventPhase phase, float x, float y, bool fromMouse = false);
    void dispatchPointer(const platform::PointerEvent& ptr);
    void dispatchTextChar(char ch);
    void dispatchBackspace();
    void tickFrame(float dtSeconds);
    void renderSingleFrame();

private:
    enum class BrowserModeKind : std::uint8_t {
        PickVideo = 0,
        PickSubtitle,
    };

    struct SubtitleChoice {
        enum class Kind : std::uint8_t {
            Off,
            ExternalSidecar,
            EmbeddedTrack,
            BrowseFile,
        };
        Kind kind { Kind::Off };
        std::string label;
        std::string uri;
        int embeddedTrackId { -1 };
    };

    struct AddSourceModalState {
        enum class Field : int {
            Protocol = 0,
            Label = 1,
            Location = 2,
            Username = 3,
            Password = 4,
            Domain = 5,
            SaveCredentials = 6,
            FilenameEncoding = 7,
            Submit = 8,
            Cancel = 9
        };

        bool open { false };
        int protocolIndex { 0 }; // 0=smb, 1=smbs, 2=webdavs, 3=webdav, 4=ftp, 5=ftps, 6=file
        std::string label;
        std::string location;
        std::string username;
        std::string password;
        std::string domain;
        bool saveCredentials { true };
        int filenameEncodingIndex { 0 }; // 0 = App Default, 1..N = kitfs::supportedTextEncodings()
        Field focusedField { Field::Location };
        bool oskOpen { false };
        int oskRow { 1 };
        int oskCol { 0 };
        bool oskUpper { false };
    };

    struct PlayerTouchState {
        bool active { false };
        bool draggingTimeline { false };
        bool draggingOverlay { false };
        bool holdSeekActive { false };
        int holdSeekDir { 0 }; // -1 = left, +1 = right
        float startX { 0.0f };
        float startY { 0.0f };
        float lastY { 0.0f };
        float dragAccumY { 0.0f };
        float holdSeconds { 0.0f };
    };

    void configureDefaultMounts();
    void applyEffectiveLayoutMode();
    kit2d::Point computeLogicalUiSize() const;
    bool isTextEntryActive() const noexcept;
    void openBrowser(BrowserModeKind mode);
    void handleBrowserFileOpened(kitfs::Resource resource);
    kitfs::ui::BrowserOptions browserOptions();
    void dispatchPointers(const std::vector<kit2d::PointerInput>& events);
    std::optional<std::string> discoverSidecarSubtitles(const kitfs::Resource& videoResource);
    void applyPendingMediaTracks();
    void saveActiveMoviePrefs(
        std::optional<int> audioTrackOverride = std::nullopt,
        std::optional<bool> showSubsOverride = std::nullopt,
        std::optional<core::SavedSubtitleKind> subKindOverride = std::nullopt,
        std::optional<std::string> extSubUriOverride = std::nullopt,
        std::optional<int> embSubIdOverride = std::nullopt,
        std::optional<std::string> encodingOverride = std::nullopt
    );
    void rebuildSubtitleChoices();
    void closeActiveVideoToBrowser();

    void openAddSourceModal();
    std::vector<AddSourceModalState::Field> visibleAddSourceFields() const;
    std::string* activeAddSourceTextBuffer();
    void handleAddSourceCommand(platform::UiCommand cmd);
    void handleAddSourceOskCommand(platform::UiCommand cmd);
    void handleAddSourceTap(float wx, float wy, bool openOskOnFieldTap);
    void handleAddSourcePointer(const platform::PointerEvent& ptr);
    void submitAddSourceModal();

    void handleBrowserCommand(platform::UiCommand cmd);
    void handlePlayerCommand(platform::UiCommand cmd);
    void handleSettingsOverlayCommand(platform::UiCommand cmd);
    void handleSubtitleOverlayCommand(platform::UiCommand cmd);
    void handleAudioOverlayCommand(platform::UiCommand cmd);
    void handlePlayerTouch(platform::TouchEventPhase phase, float wx, float wy);
    void handlePlayerTapAtWorld(float wx, float wy);
    void handlePlayerPointer(const platform::PointerEvent& ptr);
    bool handleBrowserEncodingPillTap(float wx, float wy);
    bool handleBrowserEncodingPillClick(const platform::PointerEvent& ptr);
    void triggerTapSeek(int direction);
    void scrubTimelineAtX(float wx, int w);
    void cycleSubtitleEncoding(int delta);
    void cycleFilenameEncoding(int delta);
    void cyclePlaybackMode(int delta);
    void cycleRemoteSeekMode(int delta);
    std::string activeSubtitleSummary() const;
    std::string activeAudioSummary() const;
    std::vector<media::MediaTrackInfo> selectableAudioTracks() const;
    void updateActiveSubtitleTexture();
    void enqueueSubtitlePreRender(const std::string& text, int maxWidthPx, float fontSizePx);
    void stopSubtitlePreRenderWorker();
    void subtitlePreRenderLoop();
    void updateThumbnailTextureForActiveSegment();
    void flushThumbnailRequests();

    void renderFrame();
    void renderBrowser(kit2d::Graphics& g, int w, int h);
    void renderAddSourceModal(kit2d::Graphics& g, int w, int h);
    void renderPlayer(kit2d::Graphics& g, int w, int h);
    void renderPlayerHud(kit2d::Graphics& g, int w, int h);
    void renderSettingsOverlay(kit2d::Graphics& g, int w, int h);
    void renderSubtitleOverlay(kit2d::Graphics& g, int w, int h);
    void renderAudioOverlay(kit2d::Graphics& g, int w, int h);

    LaunchOptions options_ {};
    kit2d::DeviceFormFactor detectedFormFactor_ { kit2d::DeviceFormFactor::Desktop };
    core::LayoutPreference layoutPref_ { core::LayoutPreference::Auto };
    platform::AppPlatform platform_;
    kit2d::Viewport uiViewport_ { 1280.0f, 720.0f, kit2d::Viewport::Fit };
    kit2d::SpriteBatch spriteBatch_ { 2048 };
    int logicalW_ { 1280 };
    int logicalH_ { 720 };

    kitfs::FileSystem fileSystem_;
    std::unique_ptr<core::PlayerConfig> config_;
    std::unique_ptr<kitfs::ui::BrowserView> browserView_;
    BrowserModeKind browserMode_ { BrowserModeKind::PickVideo };
    AddSourceModalState addSourceModal_ {};

    std::unique_ptr<media::IMediaEngine> engine_;
    std::unique_ptr<media::ThumbnailService> thumbnails_;
    core::SegmentSeekController seek_ { core::SegmentSeekController::kDefaultSegmentMs };
    core::SeekRepeatGate seekGate_;
    // Input only marks work; tickFrame submits the final target once per frame.
    bool thumbnailRequestPending_ { false };

    AppScreen screen_ { AppScreen::Browser };
    PlayerOverlay overlay_ { PlayerOverlay::None };
    kitfs::Resource activeVideo_;
    std::string activeMediaKey_;
    std::string activeDirectUrl_;
    struct StreamFallback {
        std::string url, title, key, subtitle;
        kitfs::Protocol protocol;
    };
    std::optional<StreamFallback> pendingStreamFallback_;
    std::string activeVideoTitle_;
    kitfs::Protocol activeVideoProtocol_ { kitfs::Protocol::Local };

    std::uint64_t lastVideoFrameIndex_ { 0 };
    float hudVisibleTimer_ { 0.0f };
    PlayerTouchState playerTouch_ {};
    int pendingTapZone_ { 0 }; // -1 = left side pending tap, +1 = right side pending tap
    float pendingTapTimer_ { 0.0f };
    int seekTapRippleDir_ { 0 }; // -1 = left side ripple, +1 = right side ripple
    float seekTapRippleTimer_ { 0.0f };
    std::string statusBanner_;
    float statusBannerTimer_ { 0.0f };
    bool isBackgrounded_ { false };
    bool running_ { false };
    core::PlaybackMode selectedPlaybackMode_ { core::PlaybackMode::Auto };
    bool pauseAfterReopen_ { false };
    bool cecScrubbing_ { false };
    unsigned cecPressedMask_ { 0 };
    core::CecSeekStepper cecStepper_;

    // Subtitle, Filename Encoding & Audio state
    bool showSubtitles_ { false };
    int selectedEmbeddedSubTrackId_ { -1 };
    std::optional<int> pendingSavedAudioTrackId_;
    std::optional<int> pendingSavedEmbeddedSubTrackId_;
    subtitles::SubtitleEncoding selectedSubEncoding_ { subtitles::SubtitleEncoding::Auto };
    kitfs::TextEncoding selectedFsEncoding_ { kitfs::TextEncoding::Auto };
    std::optional<subtitles::SubtitleTrack> activeExtSub_;
    std::vector<std::pair<std::string, std::string>> discoveredSidecars_; // (label, uri)
    std::vector<SubtitleChoice> subtitleChoices_;
    int settingsOverlayIndex_ { 0 }; // 0=Show Subs, 1=Subtitles, 2=Sub Encoding, 3=Audio, 4=Filename Encoding, 5=Playback Mode, 6=Remote Seek
    int subtitleOverlayIndex_ { 0 };
    int subtitleOverlayScroll_ { 0 };
    int audioOverlayIndex_ { 0 };
    int audioOverlayScroll_ { 0 };
    bool returnToSettingsFromSubmenu_ { false };
    std::string lastRenderedSubtitleText_;
    float lastSubtitlePixelScale_ { 0.0f };
    int lastSubtitleLogicalWidth_ { 0 };
    float lastSubtitleFontSize_ { 0.0f };

    struct SubtitleCacheEntry {
        std::string text;
        int maxWidthPx { 0 };
        int fontSizeDeciPx { 0 };
        subtitles::RenderedSubtitleBitmap bitmap;
    };
    struct SubtitleRenderJob {
        std::string text;
        int maxWidthPx { 0 };
        float fontSizePx { 0.0f };
    };
    std::mutex subtitleCacheMutex_;
    std::condition_variable subtitleCacheCv_;
    std::deque<SubtitleCacheEntry> subtitleCache_;
    std::deque<SubtitleRenderJob> subtitleRenderQueue_;
    bool subtitleWorkerStop_ { false };
    std::thread subtitleWorker_;
};

} // namespace movieblast::ui
