#include "Sapi5ToOpus.h"

#include <utility>

#include "OggOpusEncoder.h"
#include "../speech/IAudioStreamSink.h"
#include "../speech/Sapi5SpeechProvider.h"

namespace spokenloom::audio {
namespace {

class OpusPcmSink final : public speech::IAudioStreamSink {
public:
    OpusPcmSink(OggOpusEncoder& encoder, AudioFormat expectedFormat)
        : encoder_(encoder), expectedFormat_(expectedFormat) {
    }

    bool onAudioFormat(const AudioFormat& format) override {
        if (format.sampleRateHz != expectedFormat_.sampleRateHz ||
            format.channels != expectedFormat_.channels ||
            format.sampleFormat != SampleFormat::Signed16BitInteger) {
            error_ = "SAPI did not produce the requested Opus input format.";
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
        return encoder_.writePcm16(samples, error_);
    }

    [[nodiscard]] const std::string& error() const noexcept {
        return error_;
    }

private:
    OggOpusEncoder& encoder_;
    AudioFormat expectedFormat_;
    bool formatAccepted_{false};
    std::string error_;
};

} // namespace

bool createSapi5Opus(
    const speech::SpeechVoiceInfo& voice,
    std::wstring_view text,
    const std::filesystem::path& destination,
    const EncoderSettings& settings,
    std::stop_token stopToken,
    std::function<void(std::size_t completedCharacters, std::size_t totalCharacters)> progress,
    std::string& error) {

    error.clear();

    OggOpusEncoder encoder;
    if (!encoder.begin(destination, settings, error)) {
        return false;
    }

    OpusPcmSink sink(encoder, settings.outputFormat());
    speech::Sapi5SpeechProvider provider(voice);
    speech::SpeechRequest request{
        settings.outputFormat(),
        std::move(progress)
    };

    if (!provider.generate(text, request, sink, stopToken, error)) {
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

    if (!encoder.finish(error)) {
        encoder.abort();
        return false;
    }

    return true;
}

} // namespace spokenloom::audio
