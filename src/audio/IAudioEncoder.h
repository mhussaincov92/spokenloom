#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>

#include "AudioFormat.h"
#include "EncoderCapabilities.h"
#include "EncoderSettings.h"

namespace spokenloom::audio {

class IAudioEncoder {
public:
    virtual ~IAudioEncoder() = default;

    [[nodiscard]] virtual const EncoderCapabilities& capabilities() const noexcept = 0;

    // Begin opens the final destination. Implementations must not create an
    // intermediate WAV file as a staging step.
    virtual bool begin(
        const std::filesystem::path& destination,
        const EncoderSettings& settings,
        std::string& error) = 0;

    // Samples are interleaved when the selected output is stereo.
    // sampleCount must be a multiple of the configured channel count.
    virtual bool writePcm16(
        std::span<const std::int16_t> interleavedSamples,
        std::string& error) = 0;

    // Finish writes container trailers/metadata and closes the final file.
    virtual bool finish(std::string& error) = 0;

    // Abort closes and removes or clearly invalidates an incomplete output.
    virtual void abort() noexcept = 0;
};

} // namespace spokenloom::audio
