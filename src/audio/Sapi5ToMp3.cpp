#include "Sapi5ToMp3.h"

#include <chrono>
#include <utility>

#include "Mp3Encoder.h"
#include "../speech/ISpeechProvider.h"
#include "../speech/Sapi5SpeechProvider.h"

namespace spokenloom::audio {
namespace {

class Mp3PcmSink final : public speech::IAudioStreamSink {
public:
    Mp3PcmSink(Mp3Encoder& encoder, AudioFormat expectedFormat)
        : encoder_(encoder), expectedFormat_(expectedFormat) {
    }

    bool onAudioFormat(const AudioFormat& format) override {
        if (format.sampleRateHz != expectedFormat_.sampleRateHz ||
            format.channels != expectedFormat_.channels ||
            format.sampleFormat != SampleFormat::Signed16BitInteger) {
            error_ = "The speech provider did not produce the requested MP3 input format.";
            return false;
        }

        formatAccepted_ = true;
        return true;
    }

    bool onPcm16(std::span<const std::int16_t> samples) override {
        if (!formatAccepted_) {
            error_ = "The speech provider sent audio before reporting its PCM format.";
            return false;
        }

        const auto started = std::chrono::steady_clock::now();
        const bool result = encoder_.writePcm16(samples, error_);
        encoderWriteDuration_ += std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now() - started);
        return result;
    }

    [[nodiscard]] const std::string& error() const noexcept {
        return error_;
    }

    [[nodiscard]] std::chrono::nanoseconds encoderWriteDuration() const noexcept {
        return encoderWriteDuration_;
    }

private:
    Mp3Encoder& encoder_;
    AudioFormat expectedFormat_;
    bool formatAccepted_{false};
    std::chrono::nanoseconds encoderWriteDuration_{0};
    std::string error_;
};

} // namespace

bool createSpeechProviderMp3(
    speech::ISpeechProvider& provider,
    std::wstring_view text,
    const std::filesystem::path& destination,
    const EncoderSettings& settings,
    int sapiRateAdjustment,
    std::stop_token stopToken,
    std::function<void(std::size_t completedCharacters, std::size_t totalCharacters)> progress,
    std::string& error,
    ConversionMetrics* metrics) {

    error.clear();
    if (metrics != nullptr) {
        *metrics = {};
    }

    Mp3Encoder encoder;
    if (!encoder.begin(destination, settings, error)) {
        return false;
    }

    Mp3PcmSink sink(encoder, settings.outputFormat());
    speech::SpeechRequest request{
        settings.outputFormat(),
        speech::clampSapiRateAdjustment(sapiRateAdjustment),
        std::move(progress)
    };

    const auto generationStarted = std::chrono::steady_clock::now();
    const bool generated = provider.generate(text, request, sink, stopToken, error);
    const auto providerElapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now() - generationStarted);
    if (metrics != nullptr) {
        metrics->encoderWrite = sink.encoderWriteDuration();
        metrics->speechAndPcmPreparation =
            providerElapsed > metrics->encoderWrite
                ? providerElapsed - metrics->encoderWrite
                : std::chrono::nanoseconds{0};
    }

    if (!generated) {
        if (error.empty()) {
            error = sink.error();
        }
        if (stopToken.stop_requested()) {
            error = "Conversion cancelled.";
        }
        encoder.abort();
        return false;
    }

    if (stopToken.stop_requested()) {
        error = "Conversion cancelled.";
        encoder.abort();
        return false;
    }

    if (!sink.error().empty()) {
        error = sink.error();
        encoder.abort();
        return false;
    }

    const auto finalisationStarted = std::chrono::steady_clock::now();
    const bool finalised = encoder.finish(error);
    if (metrics != nullptr) {
        metrics->encoderFinalisation =
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now() - finalisationStarted);
    }
    if (!finalised) {
        encoder.abort();
        return false;
    }

    return true;
}

bool createSapi5Mp3(
    const speech::SpeechVoiceInfo& voice,
    std::wstring_view text,
    const std::filesystem::path& destination,
    const EncoderSettings& settings,
    int sapiRateAdjustment,
    std::stop_token stopToken,
    std::function<void(std::size_t completedCharacters, std::size_t totalCharacters)> progress,
    std::string& error,
    ConversionMetrics* metrics) {

    speech::Sapi5SpeechProvider provider(voice);
    return createSpeechProviderMp3(
        provider,
        text,
        destination,
        settings,
        sapiRateAdjustment,
        stopToken,
        std::move(progress),
        error,
        metrics);
}

} // namespace spokenloom::audio
