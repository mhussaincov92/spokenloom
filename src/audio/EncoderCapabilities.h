#pragma once

#include <cstdint>
#include <vector>

#include "AudioFormat.h"

namespace spokenloom::audio {

enum class SampleRateRule : std::uint8_t {
    AnyPositiveRate,
    ExplicitRates
};

struct SampleRateCapabilities {
    SampleRateRule rule{SampleRateRule::ExplicitRates};
    std::vector<std::uint32_t> supportedRatesHz;

    [[nodiscard]] bool supports(std::uint32_t rateHz) const {
        if (rateHz == 0) {
            return false;
        }

        if (rule == SampleRateRule::AnyPositiveRate) {
            return true;
        }

        for (const auto supportedRate : supportedRatesHz) {
            if (supportedRate == rateHz) {
                return true;
            }
        }

        return false;
    }
};

struct EncoderCapabilities {
    bool supportsMono{true};
    bool supportsStereo{true};
    SampleRateCapabilities sampleRates{};

    // A zero minimum/maximum means the encoder adapter has not supplied
    // a bitrate range. The adapter must report actual limits before use.
    std::uint32_t minimumBitrateBps{0};
    std::uint32_t maximumBitrateBps{0};
    std::vector<std::uint32_t> supportedBitratesBps;
    bool supportsCustomBitrate{false};

    [[nodiscard]] bool supports(const AudioFormat& format) const {
        if (!format.isValid() || !sampleRates.supports(format.sampleRateHz)) {
            return false;
        }

        if (format.channels == ChannelLayout::Mono && !supportsMono) {
            return false;
        }

        if (format.channels == ChannelLayout::Stereo && !supportsStereo) {
            return false;
        }

        return true;
    }
};

} // namespace spokenloom::audio
