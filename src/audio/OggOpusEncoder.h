#pragma once

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <opus.h>

#include "IAudioEncoder.h"

namespace spokenloom::audio {

class OggOpusEncoder final : public IAudioEncoder {
public:
    OggOpusEncoder();
    ~OggOpusEncoder() override;

    OggOpusEncoder(const OggOpusEncoder&) = delete;
    OggOpusEncoder& operator=(const OggOpusEncoder&) = delete;

    [[nodiscard]] const EncoderCapabilities& capabilities() const noexcept override;

    bool begin(
        const std::filesystem::path& destination,
        const EncoderSettings& settings,
        std::string& error) override;

    bool writePcm16(
        std::span<const std::int16_t> interleavedSamples,
        std::string& error) override;

    bool finish(std::string& error) override;
    void abort() noexcept override;

private:
    bool writeHeaders(std::string& error);
    bool encodeFrame(
        const std::int16_t* samples,
        bool endOfStream,
        std::string& error);
    bool writeOggPage(
        const std::vector<unsigned char>& packet,
        bool beginningOfStream,
        bool endOfStream,
        std::uint64_t granulePosition,
        std::string& error);
    void removeIncompleteOutput() noexcept;

    EncoderCapabilities capabilities_;
    OpusEncoder* encoder_{nullptr};
    std::ofstream output_;
    std::filesystem::path destination_;
    EncoderSettings settings_{};
    std::vector<std::int16_t> pendingSamples_;
    std::uint64_t totalInputFrames_{0};
    std::uint64_t encodedInputFrames_{0};
    std::uint32_t streamSerial_{0};
    std::uint32_t pageSequence_{0};
    std::uint32_t frameSamplesPerChannel_{0};
    std::uint32_t preSkipSamples48k_{0};
    std::uint8_t channelCount_{1};
    bool outputMayExist_{false};
    bool active_{false};
};

} // namespace spokenloom::audio
