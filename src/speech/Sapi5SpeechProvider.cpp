#include "Sapi5SpeechProvider.h"

#include <windows.h>
#include <sapi.h>
#include <sphelper.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace spokenloom::speech {
namespace {

using Microsoft::WRL::ComPtr;

class ComApartment final {
public:
    ComApartment() {
        result_ = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        shouldUninitialize_ = SUCCEEDED(result_);
    }

    ~ComApartment() {
        if (shouldUninitialize_) {
            CoUninitialize();
        }
    }

    [[nodiscard]] HRESULT result() const noexcept {
        return result_;
    }

private:
    HRESULT result_{E_FAIL};
    bool shouldUninitialize_{false};
};

std::string toUtf8(std::wstring_view value) {
    if (value.empty()) {
        return {};
    }
    if (value.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)())) {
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

std::string hresultText(const char* operation, HRESULT result) {
    char buffer[160]{};
    std::snprintf(
        buffer,
        sizeof(buffer),
        "%s failed (HRESULT 0x%08lX).",
        operation,
        static_cast<unsigned long>(result));
    return buffer;
}

bool findVoiceToken(
    const std::wstring& voiceId,
    ComPtr<ISpObjectToken>& selectedToken,
    std::string& error) {

    ComPtr<IEnumSpObjectTokens> tokens;
    HRESULT result = SpEnumTokens(
        SPCAT_VOICES,
        nullptr,
        nullptr,
        tokens.GetAddressOf());

    if (FAILED(result)) {
        error = hresultText("SAPI voice enumeration", result);
        return false;
    }

    ULONG count = 0;
    result = tokens->GetCount(&count);
    if (FAILED(result)) {
        error = hresultText("SAPI voice count", result);
        return false;
    }

    for (ULONG index = 0; index < count; ++index) {
        ComPtr<ISpObjectToken> token;
        result = tokens->Item(index, token.GetAddressOf());
        if (FAILED(result)) {
            continue;
        }

        LPWSTR rawId = nullptr;
        result = token->GetId(&rawId);
        if (FAILED(result) || rawId == nullptr) {
            if (rawId != nullptr) {
                CoTaskMemFree(rawId);
            }
            continue;
        }

        const std::wstring currentId(rawId);
        CoTaskMemFree(rawId);

        if (currentId == voiceId) {
            selectedToken = std::move(token);
            return true;
        }
    }

    error = "The selected SAPI voice is no longer installed. Refresh the voice list.";
    return false;
}

std::size_t chooseChunkEnd(std::wstring_view text, std::size_t start) {
    constexpr std::size_t maxChunkCharacters = 700;
    constexpr std::size_t preferredMinimum = 350;

    const std::size_t hardEnd = (std::min)(
        text.size(),
        start + maxChunkCharacters);

    if (hardEnd == text.size()) {
        return hardEnd;
    }

    const std::size_t boundary = text.substr(start, hardEnd - start)
        .find_last_of(L" \t\r\n.,;:!?");

    if (boundary != std::wstring_view::npos &&
        boundary >= preferredMinimum) {
        return start + boundary + 1;
    }

    if (hardEnd > start &&
        text[hardEnd - 1] >= 0xD800 &&
        text[hardEnd - 1] <= 0xDBFF &&
        hardEnd < text.size() &&
        text[hardEnd] >= 0xDC00 &&
        text[hardEnd] <= 0xDFFF) {
        return hardEnd - 1;
    }

    return hardEnd;
}

bool deliverRawPcm(
    const std::vector<std::uint8_t>& bytes,
    IAudioStreamSink& sink,
    std::string& error) {

    if (bytes.empty()) {
        return true;
    }

    if ((bytes.size() % sizeof(std::int16_t)) != 0) {
        error = "SAPI returned an incomplete 16-bit PCM sample.";
        return false;
    }

    constexpr std::size_t samplesPerBlock = 16'384;
    const std::size_t totalSamples = bytes.size() / sizeof(std::int16_t);
    std::vector<std::int16_t> samples(
        (std::min)(totalSamples, samplesPerBlock));

    std::size_t sampleOffset = 0;
    while (sampleOffset < totalSamples) {
        const std::size_t blockSamples =
            (std::min)(samples.size(), totalSamples - sampleOffset);
        const std::size_t blockBytes = blockSamples * sizeof(std::int16_t);

        std::memcpy(
            samples.data(),
            bytes.data() + sampleOffset * sizeof(std::int16_t),
            blockBytes);

        if (!sink.onPcm16(std::span<const std::int16_t>(
                samples.data(),
                blockSamples))) {
            error = "The audio pipeline stopped accepting PCM samples.";
            return false;
        }

        sampleOffset += blockSamples;
    }

    return true;
}

bool renderChunk(
    ISpVoice* voice,
    std::wstring_view chunk,
    const WAVEFORMATEX& waveFormat,
    IAudioStreamSink& sink,
    std::stop_token stopToken,
    std::string& error) {

    if (stopToken.stop_requested()) {
        error = "Conversion cancelled.";
        return false;
    }

    ComPtr<IStream> memoryStream;
    HRESULT result = CreateStreamOnHGlobal(nullptr, TRUE, memoryStream.GetAddressOf());
    if (FAILED(result)) {
        error = hresultText("Creating an in-memory SAPI audio stream", result);
        return false;
    }

    ComPtr<ISpStream> speechStream;
    result = CoCreateInstance(
        CLSID_SpStream,
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(speechStream.GetAddressOf()));

    if (FAILED(result)) {
        error = hresultText("Creating a SAPI output stream", result);
        return false;
    }

    result = speechStream->SetBaseStream(
        memoryStream.Get(),
        SPDFID_WaveFormatEx,
        &waveFormat);

    if (FAILED(result)) {
        error = hresultText("Setting the SAPI PCM output format", result);
        return false;
    }

    result = voice->SetOutput(speechStream.Get(), FALSE);
    if (FAILED(result)) {
        error = hresultText("Connecting the SAPI voice to its memory stream", result);
        return false;
    }

    const std::wstring chunkText(chunk);
    result = voice->Speak(chunkText.c_str(), SPF_DEFAULT, nullptr);

    const HRESULT resetResult = voice->SetOutput(nullptr, FALSE);
    speechStream.Reset();

    if (FAILED(result)) {
        error = hresultText("SAPI speech synthesis", result);
        return false;
    }
    if (FAILED(resetResult)) {
        error = hresultText("Releasing the SAPI output stream", resetResult);
        return false;
    }

    if (stopToken.stop_requested()) {
        error = "Conversion cancelled.";
        return false;
    }

    STATSTG status{};
    result = memoryStream->Stat(&status, STATFLAG_NONAME);
    if (FAILED(result)) {
        error = hresultText("Reading the SAPI stream size", result);
        return false;
    }

    if (status.cbSize.QuadPart == 0) {
        return true;
    }

    if (status.cbSize.QuadPart >
        static_cast<ULONGLONG>((std::numeric_limits<std::size_t>::max)())) {
        error = "The generated SAPI audio chunk is too large for this process.";
        return false;
    }

    LARGE_INTEGER start{};
    result = memoryStream->Seek(start, STREAM_SEEK_SET, nullptr);
    if (FAILED(result)) {
        error = hresultText("Rewinding the SAPI memory stream", result);
        return false;
    }

    std::vector<std::uint8_t> audioBytes(
        static_cast<std::size_t>(status.cbSize.QuadPart));

    std::size_t offset = 0;
    while (offset < audioBytes.size()) {
        const ULONG requested = static_cast<ULONG>(
            (std::min)(audioBytes.size() - offset,
                       static_cast<std::size_t>(64 * 1024)));
        ULONG received = 0;
        result = memoryStream->Read(
            audioBytes.data() + offset,
            requested,
            &received);

        if (FAILED(result) || received == 0) {
            error = FAILED(result)
                ? hresultText("Reading generated SAPI PCM", result)
                : "The SAPI audio stream ended unexpectedly.";
            return false;
        }

        offset += received;
    }

    return deliverRawPcm(audioBytes, sink, error);
}

} // namespace

Sapi5SpeechProvider::Sapi5SpeechProvider(SpeechVoiceInfo voice)
    : voice_(std::move(voice)) {

    providerInfo_.id = "sapi5:" + toUtf8(voice_.id);
    providerInfo_.displayName = "SAPI 5 - " + toUtf8(voice_.displayName);
    providerInfo_.requiresNetwork = false;
}

const SpeechProviderInfo& Sapi5SpeechProvider::info() const noexcept {
    return providerInfo_;
}

bool Sapi5SpeechProvider::generate(
    std::wstring_view text,
    const SpeechRequest& request,
    IAudioStreamSink& sink,
    std::stop_token stopToken,
    std::string& error) {

    error.clear();

    if (voice_.engine != SpeechEngineKind::Sapi5 || voice_.id.empty()) {
        error = "The selected voice is not a SAPI 5 voice.";
        return false;
    }

    if (!request.outputFormat.isValid() ||
        request.outputFormat.sampleFormat != audio::SampleFormat::Signed16BitInteger) {
        error = "SAPI MP3 export requires a valid 16-bit PCM output format.";
        return false;
    }

    if (text.empty()) {
        error = "There is no text to read.";
        return false;
    }

    ComApartment apartment;
    if (FAILED(apartment.result()) && apartment.result() != RPC_E_CHANGED_MODE) {
        error = hresultText("Initializing COM for SAPI", apartment.result());
        return false;
    }

    ComPtr<ISpObjectToken> token;
    if (!findVoiceToken(voice_.id, token, error)) {
        return false;
    }

    ComPtr<ISpVoice> voice;
    HRESULT result = CoCreateInstance(
        CLSID_SpVoice,
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(voice.GetAddressOf()));

    if (FAILED(result)) {
        error = hresultText("Creating the SAPI voice", result);
        return false;
    }

    result = voice->SetVoice(token.Get());
    if (FAILED(result)) {
        error = hresultText("Selecting the SAPI voice", result);
        return false;
    }

    const int rateAdjustment = clampSapiRateAdjustment(
        request.sapiRateAdjustment);
    result = voice->SetRate(rateAdjustment);
    if (FAILED(result)) {
        error = hresultText("Applying the SAPI speaking rate", result);
        return false;
    }

    const auto& format = request.outputFormat;
    WAVEFORMATEX waveFormat{};
    waveFormat.wFormatTag = WAVE_FORMAT_PCM;
    waveFormat.nChannels = format.channelCount();
    waveFormat.nSamplesPerSec = format.sampleRateHz;
    waveFormat.wBitsPerSample = 16;
    waveFormat.nBlockAlign = static_cast<WORD>(
        waveFormat.nChannels * (waveFormat.wBitsPerSample / 8));
    waveFormat.nAvgBytesPerSec =
        waveFormat.nSamplesPerSec * waveFormat.nBlockAlign;
    waveFormat.cbSize = 0;

    if (!sink.onAudioFormat(format)) {
        error = "The audio pipeline rejected the requested PCM format.";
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
            error = "Text chunking could not make forward progress.";
            return false;
        }

        if (!renderChunk(
                voice.Get(),
                text.substr(offset, end - offset),
                waveFormat,
                sink,
                stopToken,
                error)) {
            return false;
        }

        offset = end;

        if (request.progress) {
            request.progress(offset, text.size());
        }
    }

    return true;
}

} // namespace spokenloom::speech
