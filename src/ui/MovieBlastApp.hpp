#pragma once

#include "core/PlayerConfig.hpp"
#include "core/SegmentSeekController.hpp"
#include "media/MediaEngine.hpp"
#include "media/ThumbnailService.hpp"
#include "platform/SdlPlatform.hpp"
#include "subtitles/CharsetConverter.hpp"
#include "subtitles/SubtitleParser.hpp"

#include <kit2d/scene/Viewport.hpp>
#include <kit2d/sprite/SpriteBatch.hpp>
#include <kitfs/kitfs.hpp>
#include <kitfs/ui/ui.hpp>

#include <cstdint>
#include <filesystem>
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
    std::string initialMediaUriOrPath;
    std::string initialSubtitleUriOrPath;
    std::string initialSubtitleEncoding; // e.g. "cp1253", "utf-8", "auto"
    std::string initialFilenameEncoding; // e.g. "cp1251", "cp1253", "koi8-r", "auto"
    std::vector<std::pair<std::string, std::string>> initialMounts; // (label, uri)
    bool fullscreen { false };
    bool hidden { false };
    bool useMockEngine { false };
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
    const std::optional<subtitles::SubtitleTrack>& activeExternalSubtitle() const noexcept {
        return activeExtSub_;
    }
    bool isAddSourceModalOpen() const noexcept { return addSourceModal_.open; }

    bool openVideoResource(kitfs::Resource resource);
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

    void dispatchCommand(platform::UiCommand cmd);
    void dispatchSeekEdge(int direction, bool pressed);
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

    void configureDefaultMounts();
    bool isTextEntryActive() const noexcept;
    void openBrowser(BrowserModeKind mode);
    void handleBrowserFileOpened(kitfs::Resource resource);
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
    void handleAddSourcePointer(const platform::PointerEvent& ptr);
    void submitAddSourceModal();

    void handleBrowserCommand(platform::UiCommand cmd);
    void handlePlayerCommand(platform::UiCommand cmd);
    void handleSettingsOverlayCommand(platform::UiCommand cmd);
    void handleSubtitleOverlayCommand(platform::UiCommand cmd);
    void handleAudioOverlayCommand(platform::UiCommand cmd);
    void handlePlayerPointer(const platform::PointerEvent& ptr);
    bool handleBrowserEncodingPillClick(const platform::PointerEvent& ptr);
    void cycleSubtitleEncoding(int delta);
    void cycleFilenameEncoding(int delta);
    std::string activeSubtitleSummary() const;
    std::string activeAudioSummary() const;
    std::vector<media::MediaTrackInfo> selectableAudioTracks() const;
    void updateActiveSubtitleTexture();
    void updateThumbnailTextureForActiveSegment();

    void renderFrame();
    void renderBrowser(kit2d::Graphics& g, int w, int h);
    void renderAddSourceModal(kit2d::Graphics& g, int w, int h);
    void renderPlayer(kit2d::Graphics& g, int w, int h);
    void renderPlayerHud(kit2d::Graphics& g, int w, int h);
    void renderSettingsOverlay(kit2d::Graphics& g, int w, int h);
    void renderSubtitleOverlay(kit2d::Graphics& g, int w, int h);
    void renderAudioOverlay(kit2d::Graphics& g, int w, int h);

    LaunchOptions options_ {};
    platform::SdlPlatform platform_;
    kit2d::Viewport uiViewport_ { 1280.0f, 720.0f, kit2d::Viewport::Fit };
    kit2d::SpriteBatch spriteBatch_ { 2048 };

    kitfs::FileSystem fileSystem_;
    std::unique_ptr<core::PlayerConfig> config_;
    std::unique_ptr<kitfs::ui::BrowserView> browserView_;
    BrowserModeKind browserMode_ { BrowserModeKind::PickVideo };
    AddSourceModalState addSourceModal_ {};

    std::unique_ptr<media::IMediaEngine> engine_;
    std::unique_ptr<media::ThumbnailService> thumbnails_;
    core::SegmentSeekController seek_ { core::SegmentSeekController::kDefaultSegmentMs };
    core::SeekRepeatGate seekGate_;

    AppScreen screen_ { AppScreen::Browser };
    PlayerOverlay overlay_ { PlayerOverlay::None };
    kitfs::Resource activeVideo_;
    std::string activeVideoTitle_;
    kitfs::Protocol activeVideoProtocol_ { kitfs::Protocol::Local };

    std::uint64_t lastVideoFrameIndex_ { 0 };
    media::VideoFrame scratchVideoFrame_;
    float hudVisibleTimer_ { 0.0f };
    std::string statusBanner_;
    float statusBannerTimer_ { 0.0f };
    bool running_ { false };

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
    int settingsOverlayIndex_ { 0 }; // 0=Show Subs, 1=Subtitles, 2=Sub Encoding, 3=Audio, 4=Filename Encoding
    int subtitleOverlayIndex_ { 0 };
    int subtitleOverlayScroll_ { 0 };
    int audioOverlayIndex_ { 0 };
    int audioOverlayScroll_ { 0 };
    bool returnToSettingsFromSubmenu_ { false };
    std::string lastRenderedSubtitleText_;
};

} // namespace movieblast::ui
