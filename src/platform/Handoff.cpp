#include "platform/AppPlatform.hpp"

#if defined(__ANDROID__)
#include <kit2d/platform/android/Activity.hpp>
#endif

#include <algorithm>
#include <cctype>
#include <cmath>
#include <utility>

namespace movieblast::platform {
void appendRemoteDirectionEvents(FrameEvents& events, int& activeDirection, std::uint32_t snapshot,
                                 core::RemoteSeekMode mode) {
    const unsigned held = snapshot & 3u;
    const unsigned taps = (snapshot >> 2u) & 3u;
    const unsigned last = (snapshot >> 4u) & 3u;
    const bool discrete = core::usesCecSeeking(mode);
    if (discrete) {
        // A CEC repeat may have a fresh timestamp. Only the initial press is an action;
        // held state is never allowed to drive the player's repeat timer in this mode.
        if (activeDirection != 0) events.seekEdges.push_back({ activeDirection, false });
        activeDirection = 0;
        if (taps != 0) {
            const unsigned tap = (taps & last) != 0 ? last : (taps & 2u) != 0 ? 2u : 1u;
            const int direction = tap == 1u ? -1 : 1;
            events.seekEdges.push_back({ direction, true, true });
            events.seekEdges.push_back({ direction, false, true });
            events.commands.push_back(direction < 0 ? UiCommand::Left : UiCommand::Right);
            events.anyActivity = true;
        }
        return;
    }
    const int desired = (held & last) != 0 ? (last == 1u ? -1 : 1)
        : held == 1u ? -1 : held == 2u ? 1 : 0;
    if (desired != 0 && activeDirection == desired &&
        (taps & (desired < 0 ? 1u : 2u)) != 0) {
        // UP followed by a new DOWN can both arrive between native frames.
        // The current held bit alone would swallow that new click.
        events.seekEdges.push_back({ activeDirection, false });
        activeDirection = 0;
    }
    if (activeDirection != desired) {
        if (activeDirection != 0) events.seekEdges.push_back({ activeDirection, false });
        activeDirection = desired;
        if (desired != 0) {
            events.seekEdges.push_back({ desired, true });
            events.commands.push_back(desired < 0 ? UiCommand::Left : UiCommand::Right);
        }
        events.anyActivity = true;
    }
    if (desired == 0 && taps != 0) {
        const unsigned tap = (taps & last) != 0 ? last : (taps & 2u) != 0 ? 2u : 1u;
        const int direction = tap == 1u ? -1 : 1;
        events.seekEdges.push_back({ direction, true });
        events.seekEdges.push_back({ direction, false });
        events.commands.push_back(direction < 0 ? UiCommand::Left : UiCommand::Right);
        events.anyActivity = true;
    }
}

void AppPlatform::pollRemoteDirections(FrameEvents& frame) {
#if defined(__ANDROID__)
    appendRemoteDirectionEvents(frame, remoteActiveDirection_, kit2d::android::consumeRemoteDirections(), remoteSeekMode_);
#else
    (void)frame;
#endif
}

std::optional<core::LaunchHandoffRequest> AppPlatform::pollPendingHandoff() const {
#if defined(__ANDROID__)
    auto* env = kit2d::android::environment();
    auto activity = kit2d::android::activity();
    if (!env || !activity) {
        return std::nullopt;
    }

    jclass cls = env->GetObjectClass(activity);
    if (!cls) {
        env->DeleteLocalRef(activity);
        return std::nullopt;
    }

    jmethodID mid = env->GetMethodID(cls, "consumePendingHandoff", "()[Ljava/lang/String;");
    if (!mid) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        env->DeleteLocalRef(cls);
        env->DeleteLocalRef(activity);
        return std::nullopt;
    }

    auto arr = static_cast<jobjectArray>(env->CallObjectMethod(activity, mid));
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        arr = nullptr;
    }

    std::optional<core::LaunchHandoffRequest> result;
    if (arr) {
        const jsize len = env->GetArrayLength(arr);
        auto getElem = [&](jsize idx) -> std::string {
            if (idx >= len) return {};
            auto jstr = static_cast<jstring>(env->GetObjectArrayElement(arr, idx));
            if (!jstr) return {};
            const char* chars = env->GetStringUTFChars(jstr, nullptr);
            std::string out = chars ? chars : "";
            if (chars) env->ReleaseStringUTFChars(jstr, chars);
            env->DeleteLocalRef(jstr);
            return out;
        };

        if (len >= 9) {
            core::LaunchHandoffRequest req;
            req.mediaUri = getElem(0);
            req.fallbackStreamUrl = getElem(1);
            req.displayTitle = getElem(2);
            req.filenameEncoding = getElem(3);
            req.credUsername = getElem(4);
            req.credPassword = getElem(5);
            req.credDomain = getElem(6);
            req.hasCredentials = (getElem(7) == "1");
            req.saveCredentials = (getElem(8) == "1");
            if (len >= 10) {
                req.subtitleUri = getElem(9);
            }
            if (req.valid()) {
                result = std::move(req);
            }
        }
        env->DeleteLocalRef(arr);
    }

    env->DeleteLocalRef(cls);
    env->DeleteLocalRef(activity);
    return result;
#else
    return std::nullopt;
#endif
}

} // namespace movieblast::platform
