#pragma once

#include <cstdint>

namespace spokenloom::audio {

enum class ChannelLayout : std::uint8_t {
    Mono = 1,
    Stereo = 2
};

enum class SampleFormat : std::uint8_t {
    Signed16BitInteger,
    Float32
};

struct AudioFormat {
    std::uint32_t sampleRateHz{48'000};
    ChannelLayout channels{ChannelLayout::Mono};
    SampleFormat sampleFormat{SampleFormat::Signed16BitInteger};

    [[nodiscard]] constexpr std::uint8_t channelCount() const noexcept {
        return static_cast<std::uint8_t>(channels);
    }

    [[nodiscard]] constexpr bool isValid() const noexcept {
        return sampleRateHz > 0 &&
            (channels == ChannelLayout::Mono ||
             channels == ChannelLayout::Stereo);
    }
};

} // namespace spokenloom::audio
