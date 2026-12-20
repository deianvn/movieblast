#if MOVIEBLAST_HAS_LIBVLC

#include "media/VlcMediaEngine.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace movieblast::media {

void VlcMediaEngine::StreamOpaque::cancelAll() {
    shuttingDown.store(true, std::memory_order_release);
    std::lock_guard<std::mutex> lock(activeMutex);
    for (auto& s : liveStreams) {
        if (s) s->cancel();
    }
}

VlcMediaEngine::VlcMediaEngine() {
#if defined(MOVIEBLAST_DEFAULT_VLC_PLUGINS_DIR)
    if (!std::getenv("VLC_PLUGIN_PATH")) {
        setenv("VLC_PLUGIN_PATH", MOVIEBLAST_DEFAULT_VLC_PLUGINS_DIR, 0);
    }
#endif

    const char* args[] = {
        "--no-video-title-show",
        "--no-osd",
        "--quiet",
        "--no-sub-autodetect-file",
        "--network-caching=1500",
        "--file-caching=600",
        "--avcodec-fast",
    };
    vlc_ = libvlc_new(static_cast<int>(sizeof(args) / sizeof(args[0])), args);
    if (!vlc_) {
        lastError_ = "Failed to initialize LibVLC instance.";
    }
}

VlcMediaEngine::~VlcMediaEngine() {
    close();
    if (vlc_) {
        libvlc_release(vlc_);
        vlc_ = nullptr;
    }
}

int VlcMediaEngine::mediaOpenCb(void* opaque, void** datap, std::uint64_t* sizep) {
    auto* ctx = static_cast<StreamOpaque*>(opaque);
    if (!ctx || ctx->shuttingDown.load(std::memory_order_acquire)) {
        return -1;
    }

    auto streamRes = ctx->resource.openRead();
    if (!streamRes) {
        return -1;
    }

    auto buffered = std::make_shared<core::BufferedVfsStream>(
        std::move(*streamRes),
        core::BufferedVfsStream::kDefaultBlockSize
    );
    {
        std::lock_guard<std::mutex> lock(ctx->activeMutex);
        ctx->liveStreams.push_back(buffered);
    }

    if (sizep) {
        *sizep = buffered->size().value_or(UINT64_MAX);
    }
    auto* handle = new OpenStreamHandle { std::move(buffered) };
    *datap = handle;
    return 0;
}

ssize_t VlcMediaEngine::mediaReadCb(void* opaque, unsigned char* buf, std::size_t len) {
    auto* handle = static_cast<OpenStreamHandle*>(opaque);
    if (!handle || !handle->stream) {
        return -1;
    }
    return static_cast<ssize_t>(handle->stream->read(buf, len));
}

int VlcMediaEngine::mediaSeekCb(void* opaque, std::uint64_t offset) {
    auto* handle = static_cast<OpenStreamHandle*>(opaque);
    if (!handle || !handle->stream) {
        return -1;
    }
    return handle->stream->seek(offset) ? 0 : -1;
}

void VlcMediaEngine::mediaCloseCb(void* opaque) {
    auto* handle = static_cast<OpenStreamHandle*>(opaque);
    if (!handle) {
        return;
    }
    if (handle->stream) {
        handle->stream->close();
    }
    delete handle;
}

unsigned VlcMediaEngine::videoFormatSetupCb(
    void** opaque,
    char* chroma,
    unsigned* width,
    unsigned* height,
    unsigned* pitches,
    unsigned* lines
) {
    auto* self = static_cast<VlcMediaEngine*>(*opaque);
    if (!self || !width || !height || *width == 0 || *height == 0) {
        return 0;
    }
    std::memcpy(chroma, "RGBA", 4);
    const unsigned w = *width;
    const unsigned h = *height;
    *pitches = w * 4u;
    *lines = h;

    std::lock_guard<std::mutex> lock(self->decodeMutex_);
    self->frameWidth_ = w;
    self->frameHeight_ = h;
    self->decodeBuffer_.resize(static_cast<std::size_t>(w) * h * 4u);
    return 1;
}

void VlcMediaEngine::videoFormatCleanupCb(void* opaque) {
    auto* self = static_cast<VlcMediaEngine*>(opaque);
    if (!self) return;
    std::lock_guard<std::mutex> lock(self->decodeMutex_);
    self->frameWidth_ = 0;
    self->frameHeight_ = 0;
    self->decodeBuffer_.clear();
}

void* VlcMediaEngine::videoLockCb(void* opaque, void** planes) {
    auto* self = static_cast<VlcMediaEngine*>(opaque);
    self->decodeMutex_.lock();
    *planes = self->decodeBuffer_.data();
    return nullptr;
}

void VlcMediaEngine::videoUnlockCb(void* opaque, void*, void* const*) {
    auto* self = static_cast<VlcMediaEngine*>(opaque);
    self->decodeMutex_.unlock();
}

void VlcMediaEngine::videoDisplayCb(void* opaque, void*) {
    auto* self = static_cast<VlcMediaEngine*>(opaque);
    std::lock_guard<std::mutex> lock(self->decodeMutex_);
    if (self->frameWidth_ > 0 && self->frameHeight_ > 0 && !self->decodeBuffer_.empty()) {
        self->videoBuffer_.publish(self->frameWidth_, self->frameHeight_, self->decodeBuffer_.data());
    }
}

bool VlcMediaEngine::openResource(kitfs::Resource resource, std::string* errorOut) {
    close();

    if (!vlc_) {
        const std::string err = "LibVLC failed to initialize.";
        if (errorOut) *errorOut = err;
        std::lock_guard<std::mutex> lock(stateMutex_);
        lastError_ = err;
        return false;
    }

    if (!resource.valid()) {
        const std::string err = "Invalid video resource.";
        if (errorOut) *errorOut = err;
        std::lock_guard<std::mutex> lock(stateMutex_);
        lastError_ = err;
        return false;
    }

    // For local files, let LibVLC open the local path directly (zero overhead & full container hints).
    // For remote resources (SMB/SMBS, WebDAV/WebDAVS, FTP/FTPS), stream through KitFS callbacks!
    if (auto localPath = resource.uri().toLocalPath(); localPath.has_value()) {
        media_ = libvlc_media_new_path(vlc_, localPath->string().c_str());
    } else {
        // Verify connectivity/auth upfront before creating the VLC callback pipeline.
        auto st = resource.stat();
        if (!st) {
            const std::string err = st.error().message;
            if (errorOut) *errorOut = err;
            std::lock_guard<std::mutex> lock(stateMutex_);
            lastError_ = err;
            return false;
        }
        streamOpaque_ = std::make_shared<StreamOpaque>();
        streamOpaque_->resource = std::move(resource);
        media_ = libvlc_media_new_callbacks(
            vlc_,
            &VlcMediaEngine::mediaOpenCb,
            &VlcMediaEngine::mediaReadCb,
            &VlcMediaEngine::mediaSeekCb,
            &VlcMediaEngine::mediaCloseCb,
            streamOpaque_.get()
        );
    }

    if (!media_) {
        const std::string err = "LibVLC could not create media handle.";
        if (errorOut) *errorOut = err;
        std::lock_guard<std::mutex> lock(stateMutex_);
        lastError_ = err;
        return false;
    }

    player_ = libvlc_media_player_new_from_media(media_);
    if (!player_) {
        libvlc_media_release(media_);
        media_ = nullptr;
        const std::string err = "LibVLC could not create media player.";
        if (errorOut) *errorOut = err;
        std::lock_guard<std::mutex> lock(stateMutex_);
        lastError_ = err;
        return false;
    }

    libvlc_video_set_format_callbacks(
        player_,
        &VlcMediaEngine::videoFormatSetupCb,
        &VlcMediaEngine::videoFormatCleanupCb
    );
    libvlc_video_set_callbacks(
        player_,
        &VlcMediaEngine::videoLockCb,
        &VlcMediaEngine::videoUnlockCb,
        &VlcMediaEngine::videoDisplayCb,
        this
    );
    libvlc_audio_set_volume(player_, volume_);

    if (libvlc_media_player_play(player_) != 0) {
        close();
        const std::string err = "LibVLC failed to start playback.";
        if (errorOut) *errorOut = err;
        std::lock_guard<std::mutex> lock(stateMutex_);
        lastError_ = err;
        return false;
    }

    std::lock_guard<std::mutex> lock(stateMutex_);
    lastError_.clear();
    return true;
}

void VlcMediaEngine::close() {
    if (streamOpaque_) {
        streamOpaque_->cancelAll();
    }
    if (player_) {
        libvlc_media_player_stop(player_);
        libvlc_media_player_release(player_);
        player_ = nullptr;
    }
    if (media_) {
        libvlc_media_release(media_);
        media_ = nullptr;
    }
    streamOpaque_.reset();
    videoBuffer_.clear();
}

void VlcMediaEngine::play() {
    if (player_) {
        libvlc_media_player_set_pause(player_, 0);
        if (libvlc_media_player_get_state(player_) == libvlc_Ended) {
            libvlc_media_player_stop(player_);
            libvlc_media_player_play(player_);
        }
    }
}

void VlcMediaEngine::pause() {
    if (player_) {
        libvlc_media_player_set_pause(player_, 1);
    }
}

void VlcMediaEngine::togglePause() {
    if (!player_) return;
    const auto st = state();
    if (st == PlaybackState::Playing) {
        pause();
    } else {
        play();
    }
}

void VlcMediaEngine::seekToMs(std::int64_t timeMs) {
    if (!player_) return;
    if (timeMs < 0) timeMs = 0;
    const auto st = libvlc_media_player_get_state(player_);
    if (st == libvlc_Ended || st == libvlc_Stopped) {
        libvlc_media_player_play(player_);
    }
    libvlc_media_player_set_time(player_, static_cast<libvlc_time_t>(timeMs));
}

void VlcMediaEngine::setVolume(int percent0to100) {
    volume_ = std::clamp(percent0to100, 0, 100);
    if (player_) {
        libvlc_audio_set_volume(player_, volume_);
    }
}

int VlcMediaEngine::volume() const {
    return volume_;
}

PlaybackState VlcMediaEngine::state() const {
    if (!player_) return PlaybackState::Idle;
    switch (libvlc_media_player_get_state(player_)) {
    case libvlc_Opening:
    case libvlc_Buffering:
        return PlaybackState::Opening;
    case libvlc_Playing:
        return PlaybackState::Playing;
    case libvlc_Paused:
        return PlaybackState::Paused;
    case libvlc_Ended:
        return PlaybackState::Ended;
    case libvlc_Error:
        return PlaybackState::Error;
    default:
        return PlaybackState::Idle;
    }
}

std::int64_t VlcMediaEngine::currentTimeMs() const {
    if (!player_) return 0;
    const libvlc_time_t t = libvlc_media_player_get_time(player_);
    return t > 0 ? static_cast<std::int64_t>(t) : 0;
}

std::int64_t VlcMediaEngine::durationMs() const {
    if (!player_) return 0;
    const libvlc_time_t len = libvlc_media_player_get_length(player_);
    return len > 0 ? static_cast<std::int64_t>(len) : 0;
}

double VlcMediaEngine::videoFps() const {
    if (!media_) return 23.976;
    libvlc_media_track_t** tracks = nullptr;
    const unsigned count = libvlc_media_tracks_get(media_, &tracks);
    double fps = 23.976;
    for (unsigned i = 0; i < count; ++i) {
        if (tracks[i] && tracks[i]->i_type == libvlc_track_video && tracks[i]->video) {
            const unsigned num = tracks[i]->video->i_frame_rate_num;
            const unsigned den = tracks[i]->video->i_frame_rate_den;
            if (num > 0 && den > 0) {
                const double candidate = static_cast<double>(num) / static_cast<double>(den);
                if (candidate > 1.0 && candidate < 240.0) {
                    fps = candidate;
                    break;
                }
            }
        }
    }
    if (tracks) {
        libvlc_media_tracks_release(tracks, count);
    }
    return fps;
}

std::vector<MediaTrackInfo> VlcMediaEngine::audioTracks() const {
    std::vector<MediaTrackInfo> tracks;
    if (!player_) return tracks;
    libvlc_track_description_t* head = libvlc_audio_get_track_description(player_);
    for (auto* cur = head; cur != nullptr; cur = cur->p_next) {
        tracks.push_back({ cur->i_id, cur->psz_name ? cur->psz_name : "Track" });
    }
    if (head) libvlc_track_description_list_release(head);
    return tracks;
}

int VlcMediaEngine::currentAudioTrack() const {
    return player_ ? libvlc_audio_get_track(player_) : -1;
}

void VlcMediaEngine::setAudioTrack(int trackId) {
    if (player_) {
        libvlc_audio_set_track(player_, trackId);
    }
}

std::vector<MediaTrackInfo> VlcMediaEngine::embeddedSubtitleTracks() const {
    std::vector<MediaTrackInfo> tracks;
    if (!player_) return tracks;
    libvlc_track_description_t* head = libvlc_video_get_spu_description(player_);
    for (auto* cur = head; cur != nullptr; cur = cur->p_next) {
        tracks.push_back({ cur->i_id, cur->psz_name ? cur->psz_name : "Subtitle" });
    }
    if (head) libvlc_track_description_list_release(head);
    return tracks;
}

int VlcMediaEngine::currentEmbeddedSubtitleTrack() const {
    return player_ ? libvlc_video_get_spu(player_) : -1;
}

void VlcMediaEngine::setEmbeddedSubtitleTrack(int trackId) {
    if (player_) {
        libvlc_video_set_spu(player_, trackId);
    }
}

std::string VlcMediaEngine::lastError() const {
    std::lock_guard<std::mutex> lock(stateMutex_);
    return lastError_;
}

} // namespace movieblast::media

#endif // MOVIEBLAST_HAS_LIBVLC
