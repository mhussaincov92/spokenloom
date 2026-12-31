#pragma once

#include <sapi.h>

#include <string>

namespace spokenloom::speech {

inline constexpr int kMinimumSapiRateAdjustment = -10;
inline constexpr int kMaximumSapiRateAdjustment = 10;
inline constexpr int kDefaultSapiRateAdjustment = 0;

[[nodiscard]] constexpr int clampSapiRateAdjustment(int value) noexcept {
    return value < kMinimumSapiRateAdjustment
        ? kMinimumSapiRateAdjustment
        : value > kMaximumSapiRateAdjustment
            ? kMaximumSapiRateAdjustment
            : value;
}

// Set the rate on the active voice and verify the value through GetRate.
[[nodiscard]] bool applySapiRateAdjustment(
    ISpVoice* voice,
    int requestedRate,
    std::string& error);

} // namespace spokenloom::speech
