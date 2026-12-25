#if MOVIEBLAST_HAS_LIBVLC

#include "media/VlcMediaEngine.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <utility>

#if defined(__ANDROID__)
#include <android/log.h>
#include <kit2d/platform/android/Activity.hpp>
#endif

namespace movieblast::media {

#if defined(__ANDROID__)
namespace {
kitfs::Result<jobject> acquireAndroidVideoWindow() {
    auto* env = kit2d::android::environment();
    if (!env) return kitfs::Error::make(kitfs::ErrorCode::IoError, "Android JNI environment is unavailable");
    auto activity = kit2d::android::activity();
    if (!activity) return kitfs::Error::make(kitfs::ErrorCode::IoError, "Android activity is unavailable");
    auto cls = env->GetObjectClass(activity);
    auto method = cls ? env->GetMethodID(cls, "acquireVideoWindow", "()Lorg/videolan/libvlc/AWindow;") : nullptr;
    auto window = method ? env->CallObjectMethod(activity, method) : nullptr;
    auto result = window && !env->ExceptionCheck() ? env->NewGlobalRef(window) : nullptr;
    if (env->ExceptionCheck()) {
        env->ExceptionDescribe();
        env->ExceptionClear();
    }
    if (window) env->DeleteLocalRef(window);
    if (cls) env->DeleteLocalRef(cls);
    env->DeleteLocalRef(activity);
    if (!result) return kitfs::Error::make(kitfs::ErrorCode::IoError, "Android video surface could not be attached");
    return result;
}
}
#endif

void VlcMediaEngine::StreamOpaque::cancelAll() {
    shuttingDown.store(true, std::memory_order_release);
    std::lock_guard<std::mutex> lock(activeMutex);
    for (auto& s : liveStreams) {
        if (s) s->cancel();
    }
}

VlcMediaEngine::VlcMediaEngine(std::shared_ptr<VideoFrameBuffer> frames) : videoBuffer_(std::move(frames)) {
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
#if defined(__ANDROID__)
        "--codec=mediacodec_ndk,mediacodec_jni,avcodec,all",
        "--avcodec-hw=none",
        "--mediacodec-dr",
        "--avcodec-threads=4",
        "--aout=opensles_android",
#endif
    };
    vlc_ = libvlc_new(static_cast<int>(sizeof(args) / sizeof(args[0])), args);
    if (!vlc_) {
        lastError_ = "Failed to initialize LibVLC instance.";
#if defined(__ANDROID__)
        __android_log_print(ANDROID_LOG_ERROR, "MovieBlastVLC", "libvlc_new() returned NULL");
#endif
    }
#if defined(__ANDROID__)
    else {
        libvlc_log_set(
            vlc_,
            [](void*, int level, const libvlc_log_t*, const char* fmt, va_list ap) {
                if (level < LIBVLC_WARNING) return;
                const int prio = (level >= LIBVLC_ERROR) ? ANDROID_LOG_ERROR : ANDROID_LOG_WARN;
                __android_log_vprint(prio, "MovieBlastVLC", fmt, ap);
            },
            nullptr
        );
    }
#endif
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
    unsigned w = *width;
    unsigned h = *height;
    pitches[0] = w * 4u;
    lines[0] = h;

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
    planes[0] = self->decodeBuffer_.data();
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
        self->videoBuffer_->publish(self->frameWidth_, self->frameHeight_, self->decodeBuffer_.data());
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

    const std::string mediaName = resource.name();
    const kitfs::Resource source = resource;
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

    applyMediaOptions(mediaName, streamOpaque_ != nullptr);
    const bool started = startPlayerForCurrentMedia(errorOut);
    sourceResource_ = source;
    if (!started && playbackMode_ == core::PlaybackMode::Auto) {
        const bool recovered = retryWithOtherReader();
        if (recovered && errorOut) errorOut->clear();
        return recovered;
    }
    return started;
}

bool VlcMediaEngine::openDirectUrl(const std::string& url, std::string* errorOut) {
    close();

    if (!vlc_) {
        const std::string err = "LibVLC failed to initialize.";
        if (errorOut) *errorOut = err;
        std::lock_guard<std::mutex> lock(stateMutex_);
        lastError_ = err;
        return false;
    }

    if (url.empty()) {
        const std::string err = "Direct stream URL is empty.";
        if (errorOut) *errorOut = err;
        std::lock_guard<std::mutex> lock(stateMutex_);
        lastError_ = err;
        return false;
    }

    media_ = libvlc_media_new_location(vlc_, url.c_str());
    if (!media_) {
        const std::string err = "LibVLC could not create URL media handle.";
        if (errorOut) *errorOut = err;
        std::lock_guard<std::mutex> lock(stateMutex_);
        lastError_ = err;
        return false;
    }

    applyMediaOptions(url, true);
    const bool started = startPlayerForCurrentMedia(errorOut);
    sourceUrl_ = url;
    if (!started && playbackMode_ == core::PlaybackMode::Auto) {
        const bool recovered = retryWithOtherReader();
        if (recovered && errorOut) errorOut->clear();
        return recovered;
    }
    return started;
}

void VlcMediaEngine::applyMediaOptions(std::string_view name, bool remote) {
    usingFfmpegDemux_ = shouldUseFfmpegDemux(playbackMode_, name, remote);
    if (usingFfmpegDemux_) {
        libvlc_media_add_option(media_, ":demux=avformat");
    }
    if (remote) {
        // Remote callback streams use LibVLC's imem/file access path, so raise both
        // file-caching and network-caching for smooth high-bitrate WebDAV/SMB playback.
        libvlc_media_add_option(media_, ":file-caching=3000");
        libvlc_media_add_option(media_, ":network-caching=3000");
    }
}

bool VlcMediaEngine::startPlayerForCurrentMedia(std::string* errorOut) {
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

#if defined(__ANDROID__)
    auto window = acquireAndroidVideoWindow();
    if (!window) {
        const auto error = window.error().message;
        close();
        if (errorOut) *errorOut = error;
        std::lock_guard lock(stateMutex_);
        lastError_ = error;
        return false;
    }
    androidVideoWindow_ = *window;
    auto* env = kit2d::android::environment();
    auto windowClass = env->GetObjectClass(androidVideoWindow_);
    androidSurfaceGenerationField_ = windowClass ? env->GetFieldID(windowClass, "surfaceGeneration", "I") : nullptr;
    if (windowClass) env->DeleteLocalRef(windowClass);
    if (!androidSurfaceGenerationField_ || env->ExceptionCheck()) {
        env->ExceptionDescribe();
        env->ExceptionClear();
        close();
        const std::string error = "Android video surface lifecycle bridge is unavailable";
        if (errorOut) *errorOut = error;
        std::lock_guard lock(stateMutex_);
        lastError_ = error;
        return false;
    }
    androidSurfaceGeneration_ = env->GetIntField(androidVideoWindow_, androidSurfaceGenerationField_);
    libvlc_media_player_set_android_context(player_, androidVideoWindow_);
    lastStatsAt_ = std::chrono::steady_clock::now();
    __android_log_print(ANDROID_LOG_INFO, "MovieBlastVLC", "Using native Android video surface");
#else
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
#endif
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
    pendingSeekMs_.reset();
    sourceResource_ = {};
    sourceUrl_.clear();
    playbackNotice_.clear();
    fallbackAttempted_ = false;
    playbackErrorReported_ = false;
    pauseRequested_ = false;
    pauseWhenReady_ = false;
    lastGoodPositionMs_ = 0;
    if (streamOpaque_) {
        streamOpaque_->cancelAll();
    }
    if (player_) {
        libvlc_media_player_stop(player_);
#if defined(__ANDROID__)
        libvlc_media_player_set_android_context(player_, nullptr);
#endif
        libvlc_media_player_release(player_);
        player_ = nullptr;
    }
#if defined(__ANDROID__)
    if (androidVideoWindow_) {
        kit2d::android::environment()->DeleteGlobalRef(androidVideoWindow_);
        androidVideoWindow_ = nullptr;
    }
    androidSurfaceGenerationField_ = nullptr;
    androidSurfaceGeneration_ = 0;
    suspendedVideoTrack_ = -1;
#endif
    if (media_) {
        libvlc_media_release(media_);
        media_ = nullptr;
    }
    streamOpaque_.reset();
    videoBuffer_->clear();
}

void VlcMediaEngine::play() {
    pauseRequested_ = false;
    pauseWhenReady_ = false;
    if (player_) {
        libvlc_media_player_set_pause(player_, 0);
        if (libvlc_media_player_get_state(player_) == libvlc_Ended) {
            libvlc_media_player_stop(player_);
            libvlc_media_player_play(player_);
        }
    }
}

void VlcMediaEngine::pause() {
    pauseRequested_ = true;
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
    // Opening is asynchronous. Resume and mode-switch seeks must wait for the input
    // thread to finish probing instead of silently disappearing during open().
    pendingSeekMs_ = timeMs;
    update();
}

void VlcMediaEngine::update() {
    if (!player_) return;
#if defined(__ANDROID__)
    const int surfaceGeneration = kit2d::android::environment()->GetIntField(
        androidVideoWindow_, androidSurfaceGenerationField_);
    if (surfaceGeneration < 0 && surfaceGeneration != androidSurfaceGeneration_) {
        const int track = libvlc_video_get_track(player_);
        if (track >= 0) {
            if (libvlc_video_set_track(player_, -1) == 0) {
                suspendedVideoTrack_ = track;
            } else {
                __android_log_print(ANDROID_LOG_ERROR, "MovieBlastVLC", "Failed to suspend the destroyed video surface");
                playbackNotice_ = "Android video surface could not be suspended";
            }
        }
        androidSurfaceGeneration_ = surfaceGeneration;
    } else if (surfaceGeneration > 0 && surfaceGeneration != androidSurfaceGeneration_) {
        const int track = suspendedVideoTrack_ >= 0 ? suspendedVideoTrack_ : libvlc_video_get_track(player_);
        const bool disabled = suspendedVideoTrack_ >= 0 || track < 0 || libvlc_video_set_track(player_, -1) == 0;
        if (track >= 0 && (!disabled || libvlc_video_set_track(player_, track) != 0)) {
            std::lock_guard lock(stateMutex_);
            lastError_ = "Android video surface could not be restored";
            playbackNotice_ = lastError_;
            __android_log_print(ANDROID_LOG_ERROR, "MovieBlastVLC", "%s", lastError_.c_str());
        }
        suspendedVideoTrack_ = -1;
        androidSurfaceGeneration_ = surfaceGeneration;
    }
    const auto now = std::chrono::steady_clock::now();
    if (media_ && now - lastStatsAt_ >= std::chrono::seconds(5)) {
        libvlc_media_stats_t stats {};
        if (libvlc_media_get_stats(media_, &stats))
            __android_log_print(ANDROID_LOG_INFO, "MovieBlastVLC",
                "Playback frames: decoded=%d displayed=%d dropped=%d",
                stats.i_decoded_video, stats.i_displayed_pictures, stats.i_lost_pictures);
        lastStatsAt_ = now;
    }
#endif
    if (inputFailed()) {
        if (playbackMode_ == core::PlaybackMode::Auto && !fallbackAttempted_) {
            retryWithOtherReader();
        } else if (!playbackErrorReported_) {
            playbackErrorReported_ = true;
            std::lock_guard<std::mutex> lock(stateMutex_);
            lastError_ = fallbackAttempted_ ? "Neither VLC nor FFmpeg could play this file."
                                         : "The selected playback reader could not play this file.";
            playbackNotice_ = "PLAYBACK ERROR: " + lastError_;
        }
        return;
    }
    const auto current = currentTimeMs();
    if (current > 0) lastGoodPositionMs_ = current;
    const auto st = libvlc_media_player_get_state(player_);
    if (st != libvlc_Playing && st != libvlc_Paused) return;
    if (pendingSeekMs_ && libvlc_media_player_is_seekable(player_)) {
        const auto duration = durationMs();
        const auto target = duration > 0 ? std::min(*pendingSeekMs_, duration - 1) : *pendingSeekMs_;
        pendingSeekMs_.reset();
        libvlc_media_player_set_time(player_, static_cast<libvlc_time_t>(target));
    }
    if (pauseWhenReady_) {
        libvlc_media_player_set_pause(player_, 1);
        pauseWhenReady_ = false;
    }
}

bool VlcMediaEngine::inputFailed() const {
    if (!player_) return false;
    const auto st = libvlc_media_player_get_state(player_);
    if (st == libvlc_Error) return true;
    // VLC 3 may report Ended rather than Error when no demuxer can open an input.
    // A normal end of a playable file must never trigger an automatic restart.
    return st == libvlc_Ended && lastGoodPositionMs_ == 0 && currentTimeMs() == 0 && durationMs() == 0;
}

bool VlcMediaEngine::retryWithOtherReader() {
    // Keep copies: openResource/openDirectUrl release the failed player and reset state.
    const auto source = sourceResource_;
    const auto url = sourceUrl_;
    if (!source.valid() && url.empty()) return false;
    const bool useFfmpeg = !usingFfmpegDemux_;
    const auto position = pendingSeekMs_.value_or(lastGoodPositionMs_);
    const bool paused = pauseRequested_;
    playbackMode_ = useFfmpeg ? core::PlaybackMode::Ffmpeg : core::PlaybackMode::Vlc;
    std::string error;
    const bool opened = source.valid() ? openResource(source, &error) : openDirectUrl(url, &error);
    playbackMode_ = core::PlaybackMode::Auto;
    fallbackAttempted_ = true; // At most one retry per open; never alternate forever.
    playbackNotice_ = opened
        ? std::string("RETRYING WITH ") + (useFfmpeg ? "FFmpeg" : "VLC")
        : "PLAYBACK FAILED: " + error;
    if (opened) {
        if (position > 0) pendingSeekMs_ = position;
        pauseRequested_ = paused;
        pauseWhenReady_ = paused;
    }
    return opened;
}

std::string VlcMediaEngine::takePlaybackNotice() {
    return std::exchange(playbackNotice_, {});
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
    if (inputFailed()) return PlaybackState::Error;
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
