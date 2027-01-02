#include <windows.h>

#include <winrt/base.h>

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "audio/AudioFormat.h"
#include "speech/VoiceCatalog.h"
#include "speech/WindowsOneCoreSpeechProvider.h"

namespace {

class ApartmentCleanup final {
public:
    ~ApartmentCleanup() {
        winrt::uninit_apartment();
    }
};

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
    std::cerr.setf(std::ios::unitbuf);
    std::cerr << "[OneCoreProbe] starting\n";
    try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        std::cerr << "[OneCoreProbe] discovery apartment ready\n";
    } catch (const winrt::hresult_error& exception) {
        std::cerr << "FAIL: could not initialise WinRT: "
                  << std::hex << static_cast<unsigned long>(exception.code())
                  << "\n";
        return 1;
    }

    ApartmentCleanup apartmentCleanup;
    std::wstring discoveryError;
    std::cerr << "[OneCoreProbe] enumerating voices\n";
    auto voices = spokenloom::speech::enumerateOneCoreVoices(discoveryError);
    std::cerr << "[OneCoreProbe] enumeration returned " << voices.size() << " voices\n";
    std::cerr << "[OneCoreProbe] discovery apartment remains active for voice handoff\n";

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
    std::cerr << "[OneCoreProbe] selected: " << selectedVoice.displayName.size()
              << " display-name characters; id length " << selectedVoice.id.size() << "\n";
    if (!selectedVoice.nativeOneCoreVoice) {
        std::cerr << "FAIL: voice discovery did not retain its native VoiceInformation object.\n";
        return 1;
    }

    spokenloom::speech::SpeechRequest request;
    request.outputFormat.sampleRateHz = 24'000;
    request.outputFormat.channels = spokenloom::audio::ChannelLayout::Mono;
    request.outputFormat.sampleFormat =
        spokenloom::audio::SampleFormat::Signed16BitInteger;

    constexpr std::wstring_view testText =
        L"Spokenloom OneCore speech synthesis test. One, two, three.";

    auto missingNativeVoice = selectedVoice;
    missingNativeVoice.nativeOneCoreVoice = nullptr;
    spokenloom::speech::WindowsOneCoreSpeechProvider missingVoiceProvider(
        std::move(missingNativeVoice));
    CaptureSink missingVoiceSink;
    std::string missingVoiceError;
    if (missingVoiceProvider.generate(
            testText, request, missingVoiceSink, std::stop_token{},
            missingVoiceError) ||
        missingVoiceError.find("Refresh the voice list") == std::string::npos) {
        std::cerr << "FAIL: a missing cached OneCore voice object was not rejected clearly.\n";
        return 1;
    }

    spokenloom::speech::WindowsOneCoreSpeechProvider provider(selectedVoice);
    std::cerr << "[OneCoreProbe] provider constructed with cached voice\n";
    CaptureSink sink;
    std::string error;
    std::cerr << "[OneCoreProbe] starting provider.generate with the cached voice on a fresh worker thread\n";
    bool generated = false;
    std::thread synthesisWorker([&]() {
        generated = provider.generate(
            testText,
            request,
            sink,
            std::stop_token{},
            error);
    });
    synthesisWorker.join();
    if (!generated) {
        std::cerr << "FAIL: OneCore could not synthesize an installed voice: "
                  << error << "\n";
        return 1;
    }
    std::cerr << "[OneCoreProbe] provider.generate returned successfully\n";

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
