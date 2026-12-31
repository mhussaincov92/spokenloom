#include "OpenAiCompatibleSpeechProvider.h"

#include <windows.h>
#include <winhttp.h>
#include <objidl.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <stop_token>
#include <string>
#include <utility>
#include <vector>

#include "OpenAiCompatibleRequest.h"

namespace spokenloom::speech {
namespace {

using Microsoft::WRL::ComPtr;

constexpr std::size_t kMaximumWavResponseBytes = 64U * 1024U * 1024U;
constexpr std::size_t kTextChunkLimit = 3500U;

std::string wideToUtf8(std::wstring_view value) {
    if (value.empty()) {
        return {};
    }
    if (value.size() >
        static_cast<std::size_t>((std::numeric_limits<int>::max)())) {
        return {};
    }

    const int inputLength = static_cast<int>(value.size());
    const int required = WideCharToMultiByte(
        CP_UTF8,
        WC_ERR_INVALID_CHARS,
        value.data(),
        inputLength,
        nullptr,
        0,
        nullptr,
        nullptr);
    if (required <= 0) {
        return {};
    }

    std::string output(static_cast<std::size_t>(required), '\0');
    if (WideCharToMultiByte(
            CP_UTF8,
            WC_ERR_INVALID_CHARS,
            value.data(),
            inputLength,
            output.data(),
            required,
            nullptr,
            nullptr) != required) {
        return {};
    }
    return output;
}

std::string hresultMessage(const char* operation, HRESULT result) {
    return std::string(operation) +
        " failed (HRESULT " +
        std::to_string(static_cast<unsigned long>(result)) + ").";
}

bool validApiKey(const std::wstring& apiKey) {
    return std::all_of(apiKey.begin(), apiKey.end(), [](wchar_t c) {
        return c >= 0x21 && c <= 0x7E;
    });
}

bool chunkBoundaryCharacter(wchar_t c) {
    return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n' ||
        c == L'.' || c == L'!' || c == L'?' || c == L';' || c == L':';
}

std::size_t nextTextChunkEnd(std::wstring_view text, std::size_t start) {
    const std::size_t maximumEnd =
        (std::min)(text.size(), start + kTextChunkLimit);
    if (maximumEnd == text.size()) {
        return maximumEnd;
    }

    const std::size_t preferredMinimum = start + 2200U;
    for (std::size_t at = maximumEnd; at > preferredMinimum; --at) {
        if (chunkBoundaryCharacter(text[at - 1U])) {
            std::size_t end = at;
            // Keep punctuation with its preceding words, but leave whitespace
            // in the next chunk so that the original text is not discarded.
            if (end > start && (text[end - 1U] == L' ' ||
                                text[end - 1U] == L'\t' ||
                                text[end - 1U] == L'\r' ||
                                text[end - 1U] == L'\n')) {
                --end;
            }
            if (end > start) {
                return end;
            }
        }
    }

    std::size_t end = maximumEnd;
    // Do not split a UTF-16 surrogate pair across two provider requests.
    if (end > start && end < text.size() &&
        text[end - 1U] >= 0xD800 && text[end - 1U] <= 0xDBFF &&
        text[end] >= 0xDC00 && text[end] <= 0xDFFF) {
        --end;
    }
    return end;
}

class UniqueWinHttpHandle final {
public:
    explicit UniqueWinHttpHandle(HINTERNET handle = nullptr) noexcept
        : handle_(handle) {}
    ~UniqueWinHttpHandle() {
        reset();
    }
    UniqueWinHttpHandle(const UniqueWinHttpHandle&) = delete;
    UniqueWinHttpHandle& operator=(const UniqueWinHttpHandle&) = delete;
    [[nodiscard]] HINTERNET get() const noexcept {
        return handle_;
    }
    void reset(HINTERNET handle = nullptr) noexcept {
        if (handle_ != nullptr) {
            WinHttpCloseHandle(handle_);
        }
        handle_ = handle;
    }
private:
    HINTERNET handle_{nullptr};
};

class CancelableRequestHandle final {
public:
    explicit CancelableRequestHandle(HINTERNET handle) noexcept
        : handle_(handle) {}
    ~CancelableRequestHandle() {
        close();
    }
    CancelableRequestHandle(const CancelableRequestHandle&) = delete;
    CancelableRequestHandle& operator=(const CancelableRequestHandle&) = delete;

    [[nodiscard]] HINTERNET get() const noexcept {
        return handle_.load(std::memory_order_acquire);
    }
    void close() noexcept {
        HINTERNET handle = handle_.exchange(nullptr, std::memory_order_acq_rel);
        if (handle != nullptr) {
            WinHttpCloseHandle(handle);
        }
    }
private:
    std::atomic<HINTERNET> handle_{nullptr};
};

struct MediaFoundationSession final {
    HRESULT result{MFStartup(MF_VERSION, MFSTARTUP_FULL)};
    ~MediaFoundationSession() {
        if (SUCCEEDED(result)) {
            MFShutdown();
        }
    }
};

struct ComApartmentSession final {
    HRESULT result{CoInitializeEx(nullptr, COINIT_MULTITHREADED)};
    ~ComApartmentSession() {
        if (SUCCEEDED(result)) {
            CoUninitialize();
        }
    }
};

bool streamWavAsPcm16(
    const std::vector<unsigned char>& wavBytes,
    const audio::AudioFormat& targetFormat,
    IAudioStreamSink& sink,
    std::stop_token stopToken,
    std::string& error) {

    if (wavBytes.size() < 44U ||
        wavBytes.size() > kMaximumWavResponseBytes ||
        !targetFormat.isValid() ||
        targetFormat.sampleFormat != audio::SampleFormat::Signed16BitInteger) {
        error = "The speech service returned an empty, oversized, or unsupported WAV response.";
        return false;
    }

    ComApartmentSession com;
    if (FAILED(com.result) && com.result != RPC_E_CHANGED_MODE) {
        error = hresultMessage("Initialising COM for WAV conversion", com.result);
        return false;
    }

    MediaFoundationSession mediaFoundation;
    if (FAILED(mediaFoundation.result)) {
        error = hresultMessage(
            "Starting Media Foundation for WAV conversion",
            mediaFoundation.result);
        return false;
    }

    HGLOBAL globalMemory = GlobalAlloc(
        GMEM_MOVEABLE,
        static_cast<SIZE_T>(wavBytes.size()));
    if (globalMemory == nullptr) {
        error = "Windows could not allocate memory for the returned WAV audio.";
        return false;
    }

    void* lockedMemory = GlobalLock(globalMemory);
    if (lockedMemory == nullptr) {
        GlobalFree(globalMemory);
        error = "Windows could not access the memory for the returned WAV audio.";
        return false;
    }
    std::memcpy(lockedMemory, wavBytes.data(), wavBytes.size());
    GlobalUnlock(globalMemory);

    ComPtr<IStream> stream;
    HRESULT result = CreateStreamOnHGlobal(
        globalMemory,
        TRUE,
        stream.GetAddressOf());
    if (FAILED(result)) {
        GlobalFree(globalMemory);
        error = hresultMessage("Creating the in-memory WAV stream", result);
        return false;
    }

    ComPtr<IMFByteStream> byteStream;
    result = MFCreateMFByteStreamOnStreamEx(
        stream.Get(),
        byteStream.GetAddressOf());
    if (FAILED(result)) {
        error = hresultMessage("Opening the in-memory WAV byte stream", result);
        return false;
    }

    ComPtr<IMFSourceReader> reader;
    result = MFCreateSourceReaderFromByteStream(
        byteStream.Get(),
        nullptr,
        reader.GetAddressOf());
    if (FAILED(result)) {
        error = hresultMessage("Opening the returned WAV audio", result);
        return false;
    }

    result = reader->SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS, FALSE);
    if (FAILED(result)) {
        error = hresultMessage("Selecting the WAV audio stream", result);
        return false;
    }
    result = reader->SetStreamSelection(
        MF_SOURCE_READER_FIRST_AUDIO_STREAM,
        TRUE);
    if (FAILED(result)) {
        error = hresultMessage("Selecting the WAV audio stream", result);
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
    const UINT32 blockAlignment = channels * (bitsPerSample / 8U);

    if (SUCCEEDED(result)) {
        result = outputType->SetUINT32(
            MF_MT_AUDIO_NUM_CHANNELS,
            channels);
    }
    if (SUCCEEDED(result)) {
        result = outputType->SetUINT32(
            MF_MT_AUDIO_SAMPLES_PER_SECOND,
            sampleRate);
    }
    if (SUCCEEDED(result)) {
        result = outputType->SetUINT32(
            MF_MT_AUDIO_BITS_PER_SAMPLE,
            bitsPerSample);
    }
    if (SUCCEEDED(result)) {
        result = outputType->SetUINT32(
            MF_MT_AUDIO_BLOCK_ALIGNMENT,
            blockAlignment);
    }
    if (SUCCEEDED(result)) {
        result = outputType->SetUINT32(
            MF_MT_AUDIO_AVG_BYTES_PER_SECOND,
            sampleRate * blockAlignment);
    }
    if (SUCCEEDED(result)) {
        result = outputType->SetUINT32(
            MF_MT_ALL_SAMPLES_INDEPENDENT,
            TRUE);
    }
    if (FAILED(result)) {
        error = hresultMessage("Preparing the output PCM format", result);
        return false;
    }

    result = reader->SetCurrentMediaType(
        MF_SOURCE_READER_FIRST_AUDIO_STREAM,
        nullptr,
        outputType.Get());
    if (FAILED(result)) {
        error =
            hresultMessage(
                "Converting the service WAV format to the requested PCM output",
                result) +
            " The Windows audio resampler may not support this input format.";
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
            MF_SOURCE_READER_FIRST_AUDIO_STREAM,
            0,
            &streamIndex,
            &flags,
            &timestamp,
            sample.GetAddressOf());
        if (FAILED(result)) {
            error = hresultMessage("Decoding the speech service WAV audio", result);
            return false;
        }

        if ((flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0U) {
            break;
        }
        if (sample == nullptr) {
            continue;
        }

        ComPtr<IMFMediaBuffer> buffer;
        result = sample->ConvertToContiguousBuffer(buffer.GetAddressOf());
        if (FAILED(result)) {
            error = hresultMessage("Reading decoded WAV samples", result);
            return false;
        }

        BYTE* data = nullptr;
        DWORD maximumLength = 0;
        DWORD currentLength = 0;
        result = buffer->Lock(&data, &maximumLength, &currentLength);
        if (FAILED(result)) {
            error = hresultMessage("Accessing decoded WAV samples", result);
            return false;
        }

        bool delivered = true;
        if (currentLength % blockAlignment != 0U) {
            error = "The WAV decoder returned PCM samples with an invalid block alignment.";
            delivered = false;
        } else if (currentLength != 0U) {
            std::vector<std::int16_t> samples(
                currentLength / sizeof(std::int16_t));
            std::memcpy(samples.data(), data, currentLength);
            delivered = sink.onPcm16(samples);
        }

        const HRESULT unlockResult = buffer->Unlock();
        if (FAILED(unlockResult) && delivered) {
            error = hresultMessage("Releasing decoded WAV samples", unlockResult);
            return false;
        }
        if (!delivered) {
            if (error.empty()) {
                error = "The audio output encoder stopped accepting samples.";
            }
            return false;
        }
    }

    return !stopToken.stop_requested();
}

bool readHttpAudio(
    const OpenAiCompatibleEndpoint& endpoint,
    const std::string& body,
    const std::wstring& apiKey,
    std::stop_token stopToken,
    std::vector<unsigned char>& response,
    std::string& error) {

    response.clear();
    UniqueWinHttpHandle session(WinHttpOpen(
        L"Spokenloom/0.1",
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0));
    if (session.get() == nullptr) {
        error = "Windows could not create an HTTP session for the speech service.";
        return false;
    }

    WinHttpSetTimeouts(session.get(), 10'000, 10'000, 30'000, 120'000);

    UniqueWinHttpHandle connection(WinHttpConnect(
        session.get(),
        endpoint.host.c_str(),
        endpoint.port,
        0));
    if (connection.get() == nullptr) {
        error = "Windows could not connect to the configured speech service.";
        return false;
    }

    UniqueWinHttpHandle request(WinHttpOpenRequest(
        connection.get(),
        L"POST",
        endpoint.path.c_str(),
        nullptr,
        WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES,
        endpoint.requestFlags));
    if (request.get() == nullptr) {
        error = "Windows could not create the speech request.";
        return false;
    }

    if (!apiKey.empty()) {
        if (!validApiKey(apiKey)) {
            error = "The speech API key contains an unsupported character.";
            return false;
        }
        const std::wstring authHeader = L"Authorization: Bearer " +
            apiKey + L"\r\n";
        if (!WinHttpAddRequestHeaders(
                request.get(),
                authHeader.c_str(),
                static_cast<DWORD>(authHeader.size()),
                WINHTTP_ADDREQ_FLAG_ADD)) {
            error = "Windows could not add the speech authorisation header.";
            return false;
        }
    }

    constexpr wchar_t contentHeaders[] =
        L"Content-Type: application/json\r\nAccept: audio/wav\r\n";
    if (!WinHttpAddRequestHeaders(
            request.get(),
            contentHeaders,
            static_cast<DWORD>(-1),
            WINHTTP_ADDREQ_FLAG_ADD)) {
        error = "Windows could not prepare the speech request headers.";
        return false;
    }

    if (body.size() > static_cast<std::size_t>((std::numeric_limits<DWORD>::max)())) {
        error = "The speech request is too large.";
        return false;
    }

    auto requestState = std::make_shared<CancelableRequestHandle>(request.get());
    request.reset();
    std::stop_callback cancelRequest(stopToken, [requestState]() {
        requestState->close();
    });

    HINTERNET requestHandle = requestState->get();
    if (requestHandle == nullptr) {
        error = "Conversion cancelled.";
        return false;
    }

    if (!WinHttpSendRequest(
            requestHandle,
            WINHTTP_NO_ADDITIONAL_HEADERS,
            0,
            const_cast<char*>(body.data()),
            static_cast<DWORD>(body.size()),
            static_cast<DWORD>(body.size()),
            0)) {
        error = stopToken.stop_requested()
            ? "Conversion cancelled."
            : "The speech request could not be sent. Windows error " +
                std::to_string(GetLastError()) + ".";
        return false;
    }

    requestHandle = requestState->get();
    if (requestHandle == nullptr) {
        error = "Conversion cancelled.";
        return false;
    }
    if (!WinHttpReceiveResponse(requestHandle, nullptr)) {
        error = stopToken.stop_requested()
            ? "Conversion cancelled."
            : "The speech service response could not be received. Windows error " +
                std::to_string(GetLastError()) + ".";
        return false;
    }

    DWORD statusCode = 0;
    DWORD statusSize = sizeof(statusCode);
    if (!WinHttpQueryHeaders(
            requestHandle,
            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX,
            &statusCode,
            &statusSize,
            WINHTTP_NO_HEADER_INDEX)) {
        error = "Windows could not read the speech service HTTP status.";
        return false;
    }

    if (statusCode < 200U || statusCode >= 300U) {
        error = "The speech service returned HTTP status " +
            std::to_string(statusCode) + ". Check the endpoint, model, voice, and API key.";
        return false;
    }

    for (;;) {
        if (stopToken.stop_requested()) {
            error = "Conversion cancelled.";
            return false;
        }

        requestHandle = requestState->get();
        if (requestHandle == nullptr) {
            error = "Conversion cancelled.";
            return false;
        }

        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(requestHandle, &available)) {
            error = stopToken.stop_requested()
                ? "Conversion cancelled."
                : "The speech response could not be read. Windows error " +
                    std::to_string(GetLastError()) + ".";
            return false;
        }
        if (available == 0U) {
            break;
        }

        if (available > kMaximumWavResponseBytes - response.size()) {
            error = "The speech service response exceeds Spokenloom's 64 MiB safety limit per text segment.";
            return false;
        }

        const std::size_t oldSize = response.size();
        response.resize(oldSize + available);
        DWORD received = 0;
        if (!WinHttpReadData(
                requestHandle,
                response.data() + oldSize,
                available,
                &received)) {
            response.resize(oldSize);
            error = stopToken.stop_requested()
                ? "Conversion cancelled."
                : "The speech response stopped while downloading. Windows error " +
                    std::to_string(GetLastError()) + ".";
            return false;
        }
        response.resize(oldSize + received);
        if (received == 0U) {
            break;
        }
    }

    if (stopToken.stop_requested()) {
        error = "Conversion cancelled.";
        return false;
    }
    if (response.size() < 44U) {
        error = "The speech service returned an empty or incomplete WAV file.";
        return false;
    }
    return true;
}

} // namespace

OpenAiCompatibleSpeechProvider::OpenAiCompatibleSpeechProvider(
    OpenAiCompatibleSpeechSettings settings,
    std::wstring apiKey)
    : settings_(std::move(settings)),
      apiKey_(std::move(apiKey)) {

    providerInfo_.id = "openai-compatible";
    providerInfo_.displayName = "OpenAI-compatible speech service";

    OpenAiCompatibleEndpoint endpoint;
    std::wstring endpointError;
    if (resolveOpenAiCompatibleEndpoint(
            settings_.baseUrl,
            endpoint,
            endpointError)) {
        providerInfo_.requiresNetwork =
            endpoint.requestFlags != 0UL ||
            (endpoint.host != L"localhost" &&
             endpoint.host != L"127.0.0.1" &&
             endpoint.host != L"::1");
    }
}

OpenAiCompatibleSpeechProvider::~OpenAiCompatibleSpeechProvider() {
    if (!apiKey_.empty()) {
        SecureZeroMemory(apiKey_.data(), apiKey_.size() * sizeof(wchar_t));
        apiKey_.clear();
    }
}

const SpeechProviderInfo&
OpenAiCompatibleSpeechProvider::info() const noexcept {
    return providerInfo_;
}

bool OpenAiCompatibleSpeechProvider::generate(
    std::wstring_view text,
    const SpeechRequest& request,
    IAudioStreamSink& sink,
    std::stop_token stopToken,
    std::string& error) {

    error.clear();
    if (!settings_.enabled) {
        error = "The OpenAI-compatible speech provider is not enabled.";
        return false;
    }
    if (text.empty()) {
        error = "There is no text to convert.";
        return false;
    }

    OpenAiCompatibleEndpoint endpoint;
    std::wstring endpointError;
    if (!resolveOpenAiCompatibleEndpoint(
            settings_.baseUrl,
            endpoint,
            endpointError)) {
        error = wideToUtf8(endpointError);
        return false;
    }

    const bool localEndpoint =
        endpoint.host == L"localhost" ||
        endpoint.host == L"127.0.0.1" ||
        endpoint.host == L"::1";
    if (!localEndpoint && apiKey_.empty()) {
        error =
            "A remote speech service requires an API key. "
            "Local loopback speech services may be used without one.";
        return false;
    }

    if (!request.outputFormat.isValid() ||
        request.outputFormat.sampleFormat !=
            audio::SampleFormat::Signed16BitInteger) {
        error = "The selected output format is not supported by the speech provider.";
        return false;
    }

    if (!sink.onAudioFormat(request.outputFormat)) {
        error = "The audio output pipeline rejected the requested PCM format.";
        return false;
    }

    std::size_t start = 0;
    while (start < text.size()) {
        if (stopToken.stop_requested()) {
            error = "Conversion cancelled.";
            return false;
        }

        const std::size_t end = nextTextChunkEnd(text, start);
        if (end <= start) {
            error = "The speech text could not be divided into safe request segments.";
            return false;
        }

        const std::wstring_view chunk = text.substr(start, end - start);
        std::string body;
        if (!buildOpenAiCompatibleSpeechRequest(
                settings_,
                chunk,
                body,
                endpointError)) {
            error = wideToUtf8(endpointError);
            return false;
        }

        std::vector<unsigned char> wavResponse;
        if (!readHttpAudio(
                endpoint,
                body,
                apiKey_,
                stopToken,
                wavResponse,
                error)) {
            return false;
        }

        if (!streamWavAsPcm16(
                wavResponse,
                request.outputFormat,
                sink,
                stopToken,
                error)) {
            if (stopToken.stop_requested()) {
                error = "Conversion cancelled.";
            }
            return false;
        }

        start = end;
        if (request.progress) {
            request.progress(start, text.size());
        }
    }

    return true;
}

} // namespace spokenloom::speech
