#pragma once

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

} // namespace spokenloom::speech
