#pragma once

#include <cstdint>
#include <array>
#include <string_view>

namespace movieblast::core {

enum class RemoteSeekMode : std::uint8_t { Auto = 0, Normal, Cec };

// Auto retains its persisted key, but follows the reliable CEC behavior.
constexpr bool usesCecSeeking(RemoteSeekMode mode) noexcept {
    return mode != RemoteSeekMode::Normal;
}

constexpr std::string_view remoteSeekModeKey(RemoteSeekMode mode) noexcept {
    switch (mode) {
    case RemoteSeekMode::Normal: return "normal";
    case RemoteSeekMode::Cec: return "cec";
    default: return "auto";
    }
}

constexpr RemoteSeekMode remoteSeekModeFromKey(std::string_view key) noexcept {
    if (key == "normal") return RemoteSeekMode::Normal;
    if (key == "cec") return RemoteSeekMode::Cec;
    return RemoteSeekMode::Auto;
}

constexpr std::string_view remoteSeekModeDisplayName(RemoteSeekMode mode) noexcept {
    switch (mode) {
    case RemoteSeekMode::Normal: return "Normal";
    case RemoteSeekMode::Cec: return "CEC";
    default: return "Auto";
    }
}

// One step per distinct press. A pause or reversal restores fine adjustment.
class CecSeekStepper {
public:
    static constexpr std::uint64_t kBurstGapMs = 1000;

    int stepForPress(int direction, std::uint64_t nowMs) noexcept {
        if (direction == 0) return 0;
        direction = direction < 0 ? -1 : 1;
        if (direction != direction_ || expired(nowMs)) nextIndex_ = 0;
        const int segments = kSteps[nextIndex_];
        if (nextIndex_ + 1 < kSteps.size()) ++nextIndex_;
        direction_ = direction;
        lastPressMs_ = nowMs;
        return segments;
    }

    int nextStep(std::uint64_t nowMs) const noexcept {
        return direction_ == 0 || expired(nowMs) ? kSteps.front() : kSteps[nextIndex_];
    }

    void reset() noexcept { direction_ = 0; nextIndex_ = 0; lastPressMs_ = 0; }

private:
    bool expired(std::uint64_t nowMs) const noexcept {
        return nowMs < lastPressMs_ || nowMs - lastPressMs_ >= kBurstGapMs;
    }
    // Compatibility mode step pattern: 10s, 10s, 30s, 60s, 300s (max 5 minutes per press).
    static constexpr std::array<int, 5> kSteps { 1, 1, 3, 6, 30 };
    int direction_ { 0 };
    std::size_t nextIndex_ { 0 };
    std::uint64_t lastPressMs_ { 0 };
};

} // namespace movieblast::core
