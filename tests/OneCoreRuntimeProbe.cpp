#include <windows.h>

#include <winrt/base.h>

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <stop_token>
#include <string>
#include <vector>

#include "audio/AudioFormat.h"
#include "speech/VoiceCatalog.h"
#include "speech/WindowsOneCoreSpeechProvider.h"

namespace {

class CaptureSink final : public spokenloom::speech::IAudioStreamSink {
public:
    bool onAudioFormat(const spokenloom::audio::AudioFormat& format) override {
        format_ = format;
        hasFormat_ = true;
        return true;
    }

    bool onPcm16(std::span<const std::int16_t> samples) override {
        if (!hasFormat_ || samples.empty()) {
            return false;
        }

        const std::size_t channels = format_.channelCount();
        if (channels == 0 || samples.size() % channels != 0) {
            return false;
        }

        sampleValues_ += samples.size();
        nonSilent_ = nonSilent_ ||
            std::any_of(samples.begin(), samples.end(),
                [](std::int16_t sample) { return sample != 0; });
        return true;
    }

    [[nodiscard]] bool hasFormat() const noexcept { return hasFormat_; }
    [[nodiscard]] const spokenloom::audio::AudioFormat& format() const noexcept {
        return format_;
    }
    [[nodiscard]] std::size_t sampleValues() const noexcept {
        return sampleValues_;
    }
    [[nodiscard]] bool nonSilent() const noexcept { return nonSilent_; }

private:
    spokenloom::audio::AudioFormat format_{};
    bool hasFormat_{false};
    std::size_t sampleValues_{0};
    bool nonSilent_{false};
};

} // namespace

int main() {
    try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
    } catch (const winrt::hresult_error& exception) {
        std::cerr << "FAIL: could not initialise WinRT: "
                  << std::hex << static_cast<unsigned long>(exception.code())
                  << "\n";
        return 1;
    }

    std::wstring discoveryError;
    auto voices = spokenloom::speech::enumerateOneCoreVoices(discoveryError);
    winrt::uninit_apartment();

    if (voices.empty()) {
        if (!discoveryError.empty()) {
            std::wcerr << L"FAIL: OneCore voice discovery failed: "
                       << discoveryError << L"\n";
            return 1;
        }
        std::cout << "SKIP: this Windows runner has no installed OneCore speech voices.\n";
        return 0;
    }

    const auto selectedVoice = voices.front();
    spokenloom::speech::WindowsOneCoreSpeechProvider provider(selectedVoice);

    spokenloom::speech::SpeechRequest request;
    request.outputFormat.sampleRateHz = 24'000;
    request.outputFormat.channels = spokenloom::audio::ChannelLayout::Mono;
    request.outputFormat.sampleFormat =
        spokenloom::audio::SampleFormat::Signed16BitInteger;

    CaptureSink sink;
    std::string error;
    constexpr std::wstring_view testText =
        L"Spokenloom OneCore speech synthesis test. One, two, three.";

    if (!provider.generate(
            testText,
            request,
            sink,
            std::stop_token{},
            error)) {
        std::cerr << "FAIL: OneCore could not synthesize an installed voice: "
                  << error << "\n";
        return 1;
    }

    if (!sink.hasFormat() ||
        sink.format().sampleRateHz != 24'000 ||
        sink.format().channels != spokenloom::audio::ChannelLayout::Mono ||
        sink.format().sampleFormat !=
            spokenloom::audio::SampleFormat::Signed16BitInteger ||
        sink.sampleValues() == 0 ||
        !sink.nonSilent()) {
        std::cerr << "FAIL: OneCore did not deliver non-silent 24 kHz mono PCM.\n";
        return 1;
    }

    std::cout << "PASS: OneCore synthesized an installed voice into "
              << sink.sampleValues() << " 16-bit PCM sample values at 24 kHz mono.\n";
    return 0;
}
