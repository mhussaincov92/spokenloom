#pragma once

#include <cstdint>

#include "AudioFormat.h"

namespace spokenloom::audio {

enum class OutputContainer : std::uint8_t {
    Mp3,
    OggOpus
};

struct EncoderSettings {
    OutputContainer outputContainer{OutputContainer::Mp3};
    ChannelLayout outputChannels{ChannelLayout::Mono};
    std::uint32_t outputSampleRateHz{48'000};

    // Zero means that the encoder should use its own default until the
    // user selects a preset or enters a custom bitrate.
    std::uint32_t targetBitrateBps{128'000};

    [[nodiscard]] constexpr AudioFormat outputFormat() const noexcept {
        return AudioFormat{
            outputSampleRateHz,
            outputChannels,
            SampleFormat::Signed16BitInteger
        };
    }
};

} // namespace spokenloom::audio
