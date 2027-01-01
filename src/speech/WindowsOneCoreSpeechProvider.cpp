#include "WindowsOneCoreSpeechProvider.h"

#include <windows.h>
#include <objidl.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>

#include <winrt/Windows.Foundation.h>
#ifdef SPOKENLOOM_ONECORE_RUNTIME_TRACE
#include <iostream>
#define ONECORE_TRACE(message) do { std::cerr << "[OneCore] " << message << std::endl; } while (false)
#else
#define ONECORE_TRACE(message) ((void)0)
#endif
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Media.SpeechSynthesis.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/base.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <limits>
#include <optional>
#include <stop_token>
#include <string>
#include <utility>
#include <vector>

namespace spokenloom::speech {
namespace {

using Microsoft::WRL::ComPtr;
using winrt::Windows::Media::SpeechSynthesis::SpeechSynthesizer;
using winrt::Windows::Media::SpeechSynthesis::SpeechSynthesisStream;
using winrt::Windows::Media::SpeechSynthesis::VoiceInformation;
using winrt::Windows::Storage::Streams::DataReader;

constexpr std::size_t kMaximumSpeechWavBytes = 64U * 1024U * 1024U;
constexpr std::size_t kMaximumTextChunkCharacters = 700U;
constexpr std::size_t kPreferredMinimumChunkCharacters = 350U;

class WinRtApartment final {
public:
    WinRtApartment() {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
    }

    ~WinRtApartment() {
        winrt::uninit_apartment();
    }

    WinRtApartment(const WinRtApartment&) = delete;
    WinRtApartment& operator=(const WinRtApartment&) = delete;
};

class MediaFoundationSession final {
public:
    MediaFoundationSession()
        : result_(MFStartup(MF_VERSION, MFSTARTUP_FULL)) {}

    ~MediaFoundationSession() {
        if (SUCCEEDED(result_)) {
            MFShutdown();
        }
    }

    [[nodiscard]] HRESULT result() const noexcept {
        return result_;
    }

private:
    HRESULT result_{E_FAIL};
};

std::string hresultMessage(const char* operation, HRESULT result) {
    char buffer[192]{};
    std::snprintf(
        buffer,
        sizeof(buffer),
        "%s failed (HRESULT 0x%08lX).",
        operation,
        static_cast<unsigned long>(result));
    return buffer;
}

std::string wideToUtf8(std::wstring_view value) {
    if (value.empty()) {
        return {};
    }
    if (value.size() >
        static_cast<std::size_t>((std::numeric_limits<int>::max)())) {
        return {};
    }

    const int sourceLength = static_cast<int>(value.size());
    const int required = WideCharToMultiByte(
        CP_UTF8,
        WC_ERR_INVALID_CHARS,
        value.data(),
        sourceLength,
        nullptr,
        0,
        nullptr,
        nullptr);
    if (required <= 0) {
        return {};
    }

    std::string result(static_cast<std::size_t>(required), '\0');
    if (WideCharToMultiByte(
            CP_UTF8,
            WC_ERR_INVALID_CHARS,
            value.data(),
            sourceLength,
            result.data(),
            required,
            nullptr,
            nullptr) != required) {
        return {};
    }
    return result;
}

std::size_t chooseChunkEnd(std::wstring_view text, std::size_t start) {
    const std::size_t hardEnd =
        (std::min)(text.size(), start + kMaximumTextChunkCharacters);

    if (hardEnd == text.size()) {
        return hardEnd;
    }

    const std::size_t boundary =
        text.substr(start, hardEnd - start).find_last_of(L" \t\r\n.,;:!?");
    if (boundary != std::wstring_view::npos &&
        boundary >= kPreferredMinimumChunkCharacters) {
        return start + boundary + 1U;
    }

    if (hardEnd > start &&
        text[hardEnd - 1U] >= 0xD800 &&
        text[hardEnd - 1U] <= 0xDBFF &&
        hardEnd < text.size() &&
        text[hardEnd] >= 0xDC00 &&
        text[hardEnd] <= 0xDFFF) {
        return hardEnd - 1U;
    }

    return hardEnd;
}

bool readSpeechStream(
    const SpeechSynthesisStream& stream,
    std::stop_token stopToken,
    std::vector<unsigned char>& wavBytes,
    std::string& error) {

    wavBytes.clear();
    const std::uint64_t streamSize = stream.Size();
    if (streamSize < 44U || streamSize > kMaximumSpeechWavBytes ||
        streamSize > static_cast<std::uint64_t>(
            (std::numeric_limits<std::uint32_t>::max)())) {
        error =
            "Windows OneCore returned an empty or oversized audio segment. "
            "The per-segment limit is 64 MiB.";
        return false;
    }

    if (stopToken.stop_requested()) {
        error = "Conversion cancelled.";
        return false;
    }

    auto inputStream = stream.GetInputStreamAt(0);
    DataReader reader(inputStream);
    auto loadOperation = reader.LoadAsync(static_cast<std::uint32_t>(streamSize));
    std::stop_callback cancelLoad(
        stopToken,
        [operation = loadOperation]() mutable {
            operation.Cancel();
        });

    const std::uint32_t loadedBytes = loadOperation.get();
    if (stopToken.stop_requested()) {
        error = "Conversion cancelled.";
        return false;
    }
    if (loadedBytes != streamSize) {
        error = "Windows OneCore returned an incomplete audio stream.";
        return false;
    }

    wavBytes.resize(loadedBytes);
    winrt::array_view<std::uint8_t> destination(
        wavBytes.data(),
        wavBytes.data() + wavBytes.size());
    reader.ReadBytes(destination);
    reader.Close();
    inputStream.Close();

    if (wavBytes.size() < 44U ||
        std::memcmp(wavBytes.data(), "RIFF", 4) != 0 ||
        std::memcmp(wavBytes.data() + 8, "WAVE", 4) != 0) {
        error = "Windows OneCore returned audio that is not a valid RIFF/WAVE stream.";
        wavBytes.clear();
        return false;
    }

    return true;
}

bool streamWavAsPcm16(
    const std::vector<unsigned char>& wavBytes,
    const audio::AudioFormat& targetFormat,
    IAudioStreamSink& sink,
    std::stop_token stopToken,
    std::string& error) {

    if (wavBytes.size() < 44U ||
        wavBytes.size() > kMaximumSpeechWavBytes ||
        !targetFormat.isValid() ||
        targetFormat.sampleFormat != audio::SampleFormat::Signed16BitInteger) {
        error = "Windows OneCore returned an empty, oversized, or unsupported WAV response.";
        return false;
    }

    HGLOBAL globalMemory = GlobalAlloc(
        GMEM_MOVEABLE,
        static_cast<SIZE_T>(wavBytes.size()));
    if (globalMemory == nullptr) {
        error = "Windows could not allocate memory for the OneCore audio segment.";
        return false;
    }

    void* lockedMemory = GlobalLock(globalMemory);
    if (lockedMemory == nullptr) {
        GlobalFree(globalMemory);
        error = "Windows could not access memory for the OneCore audio segment.";
        return false;
    }
    std::memcpy(lockedMemory, wavBytes.data(), wavBytes.size());
    GlobalUnlock(globalMemory);

    ComPtr<IStream> stream;
    HRESULT result = CreateStreamOnHGlobal(
        globalMemory, TRUE, stream.GetAddressOf());
    if (FAILED(result)) {
        GlobalFree(globalMemory);
        error = hresultMessage("Creating the in-memory OneCore WAV stream", result);
        return false;
    }

    ComPtr<IMFByteStream> byteStream;
    result = MFCreateMFByteStreamOnStreamEx(
        stream.Get(), byteStream.GetAddressOf());
    if (FAILED(result)) {
        error = hresultMessage("Opening the OneCore WAV byte stream", result);
        return false;
    }

    ComPtr<IMFSourceReader> reader;
    result = MFCreateSourceReaderFromByteStream(
        byteStream.Get(), nullptr, reader.GetAddressOf());
    if (FAILED(result)) {
        error = hresultMessage("Opening the OneCore WAV audio", result);
        return false;
    }

    result = reader->SetStreamSelection(
        static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
    if (SUCCEEDED(result)) {
        result = reader->SetStreamSelection(
            static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), TRUE);
    }
    if (FAILED(result)) {
        error = hresultMessage("Selecting the OneCore WAV audio stream", result);
        return false;
    }

    ComPtr<IMFMediaType> outputType;
    result = MFCreateMediaType(outputType.GetAddressOf());
    if (SUCCEEDED(result)) {
        result = outputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    }
    if (SUCCEEDED(result)) {
        result = outputType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
    }

    const UINT32 channels = targetFormat.channelCount();
    const UINT32 sampleRate = targetFormat.sampleRateHz;
    constexpr UINT32 bitsPerSample = 16U;
    const UINT32 blockAlignment = channels * 2U;

    if (SUCCEEDED(result)) {
        result = outputType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, channels);
    }
    if (SUCCEEDED(result)) {
        result = outputType->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, sampleRate);
    }
    if (SUCCEEDED(result)) {
        result = outputType->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, bitsPerSample);
    }
    if (SUCCEEDED(result)) {
        result = outputType->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, blockAlignment);
    }
    if (SUCCEEDED(result)) {
        result = outputType->SetUINT32(
            MF_MT_AUDIO_AVG_BYTES_PER_SECOND,
            sampleRate * blockAlignment);
    }
    if (SUCCEEDED(result)) {
        result = outputType->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
    }
    if (FAILED(result)) {
        error = hresultMessage("Preparing the OneCore PCM output format", result);
        return false;
    }

    result = reader->SetCurrentMediaType(
        static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM),
        nullptr,
        outputType.Get());
    if (FAILED(result)) {
        error =
            hresultMessage(
                "Converting OneCore audio to the requested PCM format",
                result) +
            " The Windows audio resampler may not support this format.";
        return false;
    }

    for (;;) {
        if (stopToken.stop_requested()) {
            error = "Conversion cancelled.";
            return false;
        }

        DWORD streamIndex = 0;
        DWORD flags = 0;
        LONGLONG timestamp = 0;
        ComPtr<IMFSample> sample;
        result = reader->ReadSample(
            static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM),
            0,
            &streamIndex,
            &flags,
            &timestamp,
            sample.GetAddressOf());
        if (FAILED(result)) {
            error = hresultMessage("Decoding OneCore WAV audio", result);
            return false;
        }
        if ((flags & static_cast<DWORD>(MF_SOURCE_READERF_ENDOFSTREAM)) != 0U) {
            break;
        }
        if (sample == nullptr) {
            continue;
        }

        ComPtr<IMFMediaBuffer> buffer;
        result = sample->ConvertToContiguousBuffer(buffer.GetAddressOf());
        if (FAILED(result)) {
            error = hresultMessage("Reading decoded OneCore samples", result);
            return false;
        }

        BYTE* data = nullptr;
        DWORD maximumLength = 0;
        DWORD currentLength = 0;
        result = buffer->Lock(&data, &maximumLength, &currentLength);
        if (FAILED(result)) {
            error = hresultMessage("Accessing decoded OneCore samples", result);
            return false;
        }

        bool delivered = true;
        if (currentLength % blockAlignment != 0U ||
            currentLength % sizeof(std::int16_t) != 0U) {
            error = "The OneCore decoder returned PCM with invalid block alignment.";
            delivered = false;
        } else if (currentLength != 0U) {
            std::vector<std::int16_t> samples(
                currentLength / sizeof(std::int16_t));
            std::memcpy(samples.data(), data, currentLength);
            delivered = sink.onPcm16(samples);
        }

        const HRESULT unlockResult = buffer->Unlock();
        if (FAILED(unlockResult) && delivered) {
            error = hresultMessage("Releasing decoded OneCore samples", unlockResult);
            return false;
        }
        if (!delivered) {
            if (error.empty()) {
                error = "The audio output encoder stopped accepting OneCore samples.";
            }
            return false;
        }
    }

    return !stopToken.stop_requested();
}

} // namespace

WindowsOneCoreSpeechProvider::WindowsOneCoreSpeechProvider(SpeechVoiceInfo voice)
    : voice_(std::move(voice)) {
    providerInfo_.id = "windows-onecore:" + wideToUtf8(voice_.id);
    providerInfo_.displayName = "Windows OneCore - " + wideToUtf8(voice_.displayName);
    providerInfo_.requiresNetwork = false;
}

const SpeechProviderInfo&
WindowsOneCoreSpeechProvider::info() const noexcept {
    return providerInfo_;
}

bool WindowsOneCoreSpeechProvider::generate(
    std::wstring_view text,
    const SpeechRequest& request,
    IAudioStreamSink& sink,
    std::stop_token stopToken,
    std::string& error) {

    ONECORE_TRACE("generate entered before validation");
    error.clear();
    ONECORE_TRACE("error string cleared");
    ONECORE_TRACE("voice engine value " + std::to_string(static_cast<int>(voice_.engine)));
    ONECORE_TRACE("voice identifier length " + std::to_string(voice_.id.size()));
    if (voice_.engine != SpeechEngineKind::WindowsOneCore || voice_.id.empty()) {
        error = "The selected voice is not a Windows OneCore voice.";
        return false;
    }
    ONECORE_TRACE("voice selection validation passed");
    ONECORE_TRACE("input text length " + std::to_string(text.size()));
    if (text.empty()) {
        error = "There is no text to convert.";
        return false;
    }
    ONECORE_TRACE("request sample rate " + std::to_string(request.outputFormat.sampleRateHz));
    ONECORE_TRACE("request channel count " + std::to_string(request.outputFormat.channelCount()));
    ONECORE_TRACE("request sample format " + std::to_string(static_cast<int>(request.outputFormat.sampleFormat)));
    if (!request.outputFormat.isValid() ||
        request.outputFormat.sampleFormat != audio::SampleFormat::Signed16BitInteger) {
        error = "Windows OneCore requires a valid signed 16-bit PCM output format.";
        return false;
    }
    ONECORE_TRACE("PCM format validation passed");
    if (stopToken.stop_requested()) {
        error = "Conversion cancelled.";
        return false;
    }

    try {
        ONECORE_TRACE("generate entered; initialising WinRT apartment");
        WinRtApartment apartment;
        ONECORE_TRACE("WinRT apartment ready");
        ONECORE_TRACE("calling SpeechSynthesizer::AllVoices");
        auto installedVoices = SpeechSynthesizer::AllVoices();
        ONECORE_TRACE("AllVoices returned " + std::to_string(installedVoices.Size()));
        std::optional<VoiceInformation> selectedVoice;
        const winrt::hstring requestedVoiceId(voice_.id);
        for (const auto& installedVoice : installedVoices) {
            if (installedVoice.Id() == requestedVoiceId) {
                selectedVoice = installedVoice;
                break;
            }
        }
        if (!selectedVoice.has_value()) {
            error = "The selected Windows OneCore voice is no longer installed. Refresh the voice list.";
            return false;
        }
        ONECORE_TRACE("matched selected voice");

        SpeechSynthesizer synthesizer;
        ONECORE_TRACE("SpeechSynthesizer constructed");
        synthesizer.Voice(*selectedVoice);
        ONECORE_TRACE("selected voice assigned to synthesizer");

        // Keep WinRT voice discovery/selection separate from Media Foundation
        // startup. Some Windows builds crash if MFStartup precedes AllVoices.
        ONECORE_TRACE("starting Media Foundation after voice selection");
        MediaFoundationSession mediaFoundation;
        if (FAILED(mediaFoundation.result())) {
            error = hresultMessage(
                "Starting Media Foundation for Windows OneCore audio",
                mediaFoundation.result());
            return false;
        }
        ONECORE_TRACE("Media Foundation ready");

        if (!sink.onAudioFormat(request.outputFormat)) {
            error = "The audio pipeline rejected the requested OneCore PCM format.";
            return false;
        }

        std::size_t offset = 0;
        while (offset < text.size()) {
            if (stopToken.stop_requested()) {
                error = "Conversion cancelled.";
                return false;
            }

            const std::size_t end = chooseChunkEnd(text, offset);
            if (end <= offset) {
                error = "Windows OneCore text chunking could not make forward progress.";
                return false;
            }

            const std::wstring chunkText(text.substr(offset, end - offset));
            ONECORE_TRACE("starting text synthesis chunk at offset " + std::to_string(offset));
            auto synthesisOperation =
                synthesizer.SynthesizeTextToStreamAsync(winrt::hstring(chunkText));
            ONECORE_TRACE("synthesis operation returned");
            std::stop_callback cancelSynthesis(
                stopToken,
                [operation = synthesisOperation]() mutable {
                    operation.Cancel();
                });

            SpeechSynthesisStream speechStream = synthesisOperation.get();
            ONECORE_TRACE("synthesis completed; stream size " + std::to_string(speechStream.Size()));
            if (stopToken.stop_requested()) {
                error = "Conversion cancelled.";
                return false;
            }

            std::vector<unsigned char> wavBytes;
            if (!readSpeechStream(
                    speechStream,
                    stopToken,
                    wavBytes,
                    error)) {
                speechStream.Close();
                return false;
            }

            ONECORE_TRACE("WAV bytes loaded: " + std::to_string(wavBytes.size()));
            const bool decoded = streamWavAsPcm16(
                wavBytes,
                request.outputFormat,
                sink,
                stopToken,
                error);
            wavBytes.clear();
            speechStream.Close();
            if (!decoded) {
                return false;
            }
            ONECORE_TRACE("PCM decoded to output sink");

            offset = end;
            if (request.progress) {
                request.progress(offset, text.size());
            }
        }

        synthesizer.Close();
        return true;
    } catch (const winrt::hresult_error& exception) {
        if (stopToken.stop_requested()) {
            error = "Conversion cancelled.";
        } else {
            error = hresultMessage(
                "Windows OneCore speech synthesis",
                exception.code());
        }
        return false;
    } catch (const std::exception& exception) {
        error = stopToken.stop_requested()
            ? "Conversion cancelled."
            : std::string("Windows OneCore speech synthesis failed: ") +
                exception.what();
        return false;
    } catch (...) {
        error = stopToken.stop_requested()
            ? "Conversion cancelled."
            : "Windows OneCore speech synthesis failed for an unknown reason.";
        return false;
    }
}

} // namespace spokenloom::speech
