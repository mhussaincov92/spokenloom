#pragma once

#include <filesystem>
#include <string>

#include <mfapi.h>
#include <mfobjects.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>

#include "IAudioEncoder.h"

namespace spokenloom::audio {

class Mp3Encoder final : public IAudioEncoder {
public:
    Mp3Encoder();
    ~Mp3Encoder() override;

    Mp3Encoder(const Mp3Encoder&) = delete;
    Mp3Encoder& operator=(const Mp3Encoder&) = delete;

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
    using SinkWriterPtr = Microsoft::WRL::ComPtr<IMFSinkWriter>;

    EncoderCapabilities capabilities_;
    SinkWriterPtr sinkWriter_;
    std::filesystem::path destination_;
    EncoderSettings settings_{};
    DWORD streamIndex_{0};
    std::uint64_t framesWritten_{0};
    bool mediaFoundationStarted_{false};
    bool outputMayExist_{false};
    bool active_{false};
};

} // namespace spokenloom::audio
