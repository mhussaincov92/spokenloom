#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <cstring>
#include <iostream>
#include <limits>
#include <mutex>
#include <string>
#include <utility>
#include <thread>
#include <vector>

#include "speech/OpenAiCompatibleSpeechProvider.h"

#include "speech/OpenAiCompatibleRequest.h"
#include "speech/OpenAiCompatibleDiscovery.h"
#include <winrt/Windows.Data.Json.h>
#include <winrt/base.h>
#include "audio/Sapi5ToMp3.h"
#include "audio/Sapi5ToOpus.h"

namespace {

bool check(bool passed, const char* message);


void putLittleEndian16(std::vector<unsigned char>& bytes, std::size_t offset, std::uint16_t value) {
    bytes[offset] = static_cast<unsigned char>(value & 0xFFU);
    bytes[offset + 1U] = static_cast<unsigned char>((value >> 8U) & 0xFFU);
}

void putLittleEndian32(std::vector<unsigned char>& bytes, std::size_t offset, std::uint32_t value) {
    bytes[offset] = static_cast<unsigned char>(value & 0xFFU);
    bytes[offset + 1U] = static_cast<unsigned char>((value >> 8U) & 0xFFU);
    bytes[offset + 2U] = static_cast<unsigned char>((value >> 16U) & 0xFFU);
    bytes[offset + 3U] = static_cast<unsigned char>((value >> 24U) & 0xFFU);
}

std::vector<unsigned char> makeTestWav() {
    constexpr std::uint32_t sampleRate = 24'000U;
    constexpr std::uint16_t blockAlignment = 2U;
    constexpr std::uint32_t sampleCount = 480U;
    constexpr std::uint32_t dataSize = sampleCount * blockAlignment;
    std::vector<unsigned char> bytes(44U + dataSize, 0U);

    std::memcpy(bytes.data(), "RIFF", 4U);
    putLittleEndian32(bytes, 4U, 36U + dataSize);
    std::memcpy(bytes.data() + 8U, "WAVE", 4U);
    std::memcpy(bytes.data() + 12U, "fmt ", 4U);
    putLittleEndian32(bytes, 16U, 16U);
    putLittleEndian16(bytes, 20U, 1U);
    putLittleEndian16(bytes, 22U, 1U);
    putLittleEndian32(bytes, 24U, sampleRate);
    putLittleEndian32(bytes, 28U, sampleRate * blockAlignment);
    putLittleEndian16(bytes, 32U, blockAlignment);
    putLittleEndian16(bytes, 34U, 16U);
    std::memcpy(bytes.data() + 36U, "data", 4U);
    putLittleEndian32(bytes, 40U, dataSize);

    for (std::uint32_t index = 0; index < sampleCount; ++index) {
        const std::int16_t sample =
            static_cast<std::int16_t>((index % 40U < 20U) ? 5000 : -5000);
        std::memcpy(
            bytes.data() + 44U + index * 2U,
            &sample,
            sizeof(sample));
    }
    return bytes;
}

std::vector<unsigned char> makeEmptyTestWav() {
    auto bytes = makeTestWav();
    bytes.resize(44U);
    putLittleEndian32(bytes, 4U, 36U);
    putLittleEndian32(bytes, 40U, 0U);
    return bytes;
}

std::vector<unsigned char> makeStreamingTestWav() {
    auto bytes = makeTestWav();
    // Ollama and llama.cpp use unknown-length WAV headers for streamed output.
    putLittleEndian32(bytes, 4U, 0xFFFFFFFFU);
    putLittleEndian32(bytes, 40U, 0xFFFFFFFFU);
    return bytes;
}

bool sendAll(SOCKET socket, const char* data, std::size_t size) {
    std::size_t offset = 0;
    while (offset < size) {
        const int request = static_cast<int>((std::min)(
            size - offset,
            static_cast<std::size_t>((std::numeric_limits<int>::max)())));
        const int sent = send(socket, data + offset, request, 0);
        if (sent <= 0) return false;
        offset += static_cast<std::size_t>(sent);
    }
    return true;
}

class FakeSpeechServer final {
public:
    explicit FakeSpeechServer(
        unsigned int responseStatus = 200U,
        DWORD responseDelayMs = 0U,
        std::vector<unsigned char> wav = makeTestWav())
        : responseStatus_(responseStatus),
          responseDelayMs_(responseDelayMs),
          wav_(std::move(wav)) {

        listener_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (listener_ == INVALID_SOCKET) return;

        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        address.sin_port = 0;
        if (bind(listener_, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0 ||
            listen(listener_, 1) != 0) {
            closesocket(listener_);
            listener_ = INVALID_SOCKET;
            return;
        }

        int addressLength = sizeof(address);
        if (getsockname(
                listener_,
                reinterpret_cast<sockaddr*>(&address),
                &addressLength) != 0) {
            closesocket(listener_);
            listener_ = INVALID_SOCKET;
            return;
        }

        port_ = ntohs(address.sin_port);
        worker_ = std::thread([this]() { serveOneRequest(); });
    }

    ~FakeSpeechServer() {
        if (listener_ != INVALID_SOCKET) {
            shutdown(listener_, SD_BOTH);
            closesocket(listener_);
            listener_ = INVALID_SOCKET;
        }
        if (worker_.joinable()) worker_.join();
    }

    FakeSpeechServer(const FakeSpeechServer&) = delete;
    FakeSpeechServer& operator=(const FakeSpeechServer&) = delete;

    [[nodiscard]] bool valid() const noexcept {
        return listener_ != INVALID_SOCKET && port_ != 0U;
    }
    [[nodiscard]] unsigned short port() const noexcept { return port_; }
    [[nodiscard]] bool receivedRequest() const noexcept { return receivedRequest_.load(); }
    [[nodiscard]] const std::string& requestBody() const noexcept { return requestBody_; }
    [[nodiscard]] const std::string& requestPath() const noexcept { return requestPath_; }

private:
    void serveOneRequest() {
        SOCKET client = accept(listener_, nullptr, nullptr);
        if (client == INVALID_SOCKET) return;

        std::string bytes;
        bytes.reserve(4096U);
        std::size_t headerEnd = std::string::npos;
        std::size_t contentLength = 0U;
        char buffer[4096];

        while (headerEnd == std::string::npos) {
            const int count = recv(client, buffer, sizeof(buffer), 0);
            if (count <= 0) {
                closesocket(client);
                return;
            }
            bytes.append(buffer, static_cast<std::size_t>(count));
            headerEnd = bytes.find("\r\n\r\n");
        }

        const std::string headers = bytes.substr(0U, headerEnd);
        const std::size_t firstSpace = headers.find(' ');
        const std::size_t secondSpace =
            firstSpace == std::string::npos
                ? std::string::npos
                : headers.find(' ', firstSpace + 1U);
        if (firstSpace != std::string::npos &&
            secondSpace != std::string::npos) {
            requestPath_ = headers.substr(
                firstSpace + 1U,
                secondSpace - firstSpace - 1U);
        }

        std::string lowercaseHeaders = headers;
        std::transform(
            lowercaseHeaders.begin(),
            lowercaseHeaders.end(),
            lowercaseHeaders.begin(),
            [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        const std::size_t lengthAt = lowercaseHeaders.find("content-length:");
        if (lengthAt != std::string::npos) {
            const std::size_t valueStart = lengthAt + 15U;
            const std::size_t lineEnd = lowercaseHeaders.find("\r\n", valueStart);
            contentLength = static_cast<std::size_t>(std::stoull(
                lowercaseHeaders.substr(valueStart, lineEnd - valueStart)));
        }

        const std::size_t bodyStart = headerEnd + 4U;
        while (bytes.size() - bodyStart < contentLength) {
            const int count = recv(client, buffer, sizeof(buffer), 0);
            if (count <= 0) {
                closesocket(client);
                return;
            }
            bytes.append(buffer, static_cast<std::size_t>(count));
        }

        requestBody_ = bytes.substr(bodyStart, contentLength);
        receivedRequest_.store(true);

        if (responseDelayMs_ != 0U) Sleep(responseDelayMs_);

        const std::string statusText =
            responseStatus_ == 200U ? "200 OK" :
            responseStatus_ == 401U ? "401 Unauthorized" :
            responseStatus_ == 302U ? "302 Found" :
            "500 Test Failure";
        const std::string responseBody =
            responseStatus_ == 200U
                ? std::string(reinterpret_cast<const char*>(wav_.data()), wav_.size())
                : "test error";
        const std::string redirectHeader =
            responseStatus_ == 302U
                ? "Location: http://127.0.0.1:1/redirected\r\n"
                : "";
        const std::string responseHeaders =
            "HTTP/1.1 " + statusText + "\r\n" +
            redirectHeader +
            "Content-Type: audio/wav\r\n" +
            "Content-Length: " + std::to_string(responseBody.size()) + "\r\n" +
            "Connection: close\r\n\r\n";

        (void)sendAll(client, responseHeaders.data(), responseHeaders.size());
        (void)sendAll(client, responseBody.data(), responseBody.size());
        shutdown(client, SD_BOTH);
        closesocket(client);
    }

    SOCKET listener_{INVALID_SOCKET};
    unsigned short port_{0};
    unsigned int responseStatus_{200U};
    DWORD responseDelayMs_{0U};
    std::vector<unsigned char> wav_;
    std::thread worker_;
    std::atomic<bool> receivedRequest_{false};
    std::string requestBody_;
    std::string requestPath_;
};

class FakeDiscoveryServer final {
public:
    FakeDiscoveryServer(
        std::string modelsResponse,
        std::string showResponse,
        std::string propsResponse = "{}",
        std::size_t requestCount = 3U,
        unsigned int propsStatus = 200U)
        : modelsResponse_(std::move(modelsResponse)),
          showResponse_(std::move(showResponse)),
          propsResponse_(std::move(propsResponse)),
          requestCount_(requestCount),
          propsStatus_(propsStatus) {

        listener_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (listener_ == INVALID_SOCKET) return;

        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        address.sin_port = 0;
        if (bind(listener_, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0 ||
            listen(listener_, 4) != 0) {
            closesocket(listener_);
            listener_ = INVALID_SOCKET;
            return;
        }

        int addressLength = sizeof(address);
        if (getsockname(listener_, reinterpret_cast<sockaddr*>(&address), &addressLength) != 0) {
            closesocket(listener_);
            listener_ = INVALID_SOCKET;
            return;
        }

        port_ = ntohs(address.sin_port);
        worker_ = std::thread([this]() { serveRequests(); });
    }

    ~FakeDiscoveryServer() {
        if (listener_ != INVALID_SOCKET) {
            shutdown(listener_, SD_BOTH);
            closesocket(listener_);
            listener_ = INVALID_SOCKET;
        }
        if (worker_.joinable()) worker_.join();
    }

    FakeDiscoveryServer(const FakeDiscoveryServer&) = delete;
    FakeDiscoveryServer& operator=(const FakeDiscoveryServer&) = delete;

    [[nodiscard]] bool valid() const noexcept {
        return listener_ != INVALID_SOCKET && port_ != 0U;
    }
    [[nodiscard]] unsigned short port() const noexcept { return port_; }

    [[nodiscard]] std::vector<std::string> requestPaths() const {
        std::lock_guard lock(mutex_);
        return requestPaths_;
    }

    [[nodiscard]] std::vector<std::string> requestBodies() const {
        std::lock_guard lock(mutex_);
        return requestBodies_;
    }

private:
    void serveRequests() {
        for (std::size_t requestIndex = 0; requestIndex < requestCount_; ++requestIndex) {
            SOCKET client = accept(listener_, nullptr, nullptr);
            if (client == INVALID_SOCKET) return;

            std::string bytes;
            bytes.reserve(4096U);
            std::size_t headerEnd = std::string::npos;
            std::size_t contentLength = 0U;
            char buffer[4096];

            while (headerEnd == std::string::npos) {
                const int count = recv(client, buffer, sizeof(buffer), 0);
                if (count <= 0) {
                    closesocket(client);
                    return;
                }
                bytes.append(buffer, static_cast<std::size_t>(count));
                headerEnd = bytes.find("\r\n\r\n");
            }

            const std::string headers = bytes.substr(0U, headerEnd);
            const std::size_t firstSpace = headers.find(' ');
            const std::size_t secondSpace =
                firstSpace == std::string::npos
                    ? std::string::npos
                    : headers.find(' ', firstSpace + 1U);
            std::string requestPath;
            if (firstSpace != std::string::npos &&
                secondSpace != std::string::npos) {
                requestPath = headers.substr(
                    firstSpace + 1U,
                    secondSpace - firstSpace - 1U);
            }

            std::string lowercaseHeaders = headers;
            std::transform(
                lowercaseHeaders.begin(),
                lowercaseHeaders.end(),
                lowercaseHeaders.begin(),
                [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            const std::size_t lengthAt = lowercaseHeaders.find("content-length:");
            if (lengthAt != std::string::npos) {
                const std::size_t valueStart = lengthAt + 15U;
                const std::size_t lineEnd = lowercaseHeaders.find("\r\n", valueStart);
                contentLength = static_cast<std::size_t>(std::stoull(
                    lowercaseHeaders.substr(valueStart, lineEnd - valueStart)));
            }

            const std::size_t bodyStart = headerEnd + 4U;
            while (bytes.size() - bodyStart < contentLength) {
                const int count = recv(client, buffer, sizeof(buffer), 0);
                if (count <= 0) {
                    closesocket(client);
                    return;
                }
                bytes.append(buffer, static_cast<std::size_t>(count));
            }
            const std::string requestBody = bytes.substr(bodyStart, contentLength);

            {
                std::lock_guard lock(mutex_);
                requestPaths_.push_back(requestPath);
                requestBodies_.push_back(requestBody);
            }

            const bool isPropsRequest =
                requestPath.rfind("/props", 0) == 0;
            const std::string& responseBody =
                requestPath == "/v1/models" ? modelsResponse_ :
                isPropsRequest ? propsResponse_ :
                showResponse_;
            const unsigned int responseStatus =
                isPropsRequest ? propsStatus_ : 200U;
            const char* responseReason =
                responseStatus == 404U ? "Not Found" :
                responseStatus == 405U ? "Method Not Allowed" :
                responseStatus == 501U ? "Not Implemented" : "OK";
            const std::string responseHeaders =
                "HTTP/1.1 " + std::to_string(responseStatus) + " " +
                responseReason + "\r\n"
                "Content-Type: application/json\r\n" +
                std::string("Content-Length: ") +
                std::to_string(responseBody.size()) +
                "\r\nConnection: close\r\n\r\n";

            (void)sendAll(client, responseHeaders.data(), responseHeaders.size());
            (void)sendAll(client, responseBody.data(), responseBody.size());
            shutdown(client, SD_BOTH);
            closesocket(client);
        }
    }

    SOCKET listener_{INVALID_SOCKET};
    unsigned short port_{0};
    std::string modelsResponse_;
    std::string showResponse_;
    std::string propsResponse_;
    std::size_t requestCount_{3U};
    unsigned int propsStatus_{200U};
    std::thread worker_;
    mutable std::mutex mutex_;
    std::vector<std::string> requestPaths_;
    std::vector<std::string> requestBodies_;
};

class CollectingPcmSink final : public spokenloom::speech::IAudioStreamSink {
public:
    bool onAudioFormat(const spokenloom::audio::AudioFormat& format) override {
        format_ = format;
        formatReceived_ = true;
        return true;
    }
    bool onPcm16(std::span<const std::int16_t> samples) override {
        samples_.insert(samples_.end(), samples.begin(), samples.end());
        return true;
    }

    spokenloom::audio::AudioFormat format_{};
    bool formatReceived_{false};
    std::vector<std::int16_t> samples_;
};

bool runOpenAiCompatibleRuntimeTests() {
    WSADATA winsock{};
    if (WSAStartup(MAKEWORD(2, 2), &winsock) != 0) return false;

    bool passed = true;
    passed = check(
        !spokenloom::speech::requiresOpenAiCompatibleApiKey(
            spokenloom::speech::OpenAiCompatibleNetworkScope::Loopback) &&
        !spokenloom::speech::requiresOpenAiCompatibleApiKey(
            spokenloom::speech::OpenAiCompatibleNetworkScope::PrivateNetwork),
        "Loopback and private LAN/VPN endpoints may be used without an API key.") && passed;
    passed = check(
        spokenloom::speech::requiresOpenAiCompatibleApiKey(
            spokenloom::speech::OpenAiCompatibleNetworkScope::PublicNetwork) &&
        spokenloom::speech::requiresOpenAiCompatibleApiKey(
            spokenloom::speech::OpenAiCompatibleNetworkScope::UnclassifiedHost),
        "Public and unclassified endpoints require an API key.") && passed;
    {
        spokenloom::speech::LlamaCppSpeechCapabilities capabilities;
        std::wstring error;
        const bool parsed = spokenloom::speech::parseLlamaCppSpeechCapabilities(
            R"json({"default_generation_settings":{},"voices":["speaker-1"]})json",
            capabilities,
            error);
        passed = check(
            parsed && capabilities.metadataAvailable &&
                capabilities.speechSupportKnown &&
                capabilities.speechCapable &&
                capabilities.voices.size() == 1U,
            "llama.cpp /props marks speech capability only when it explicitly returns TTS voices.") && passed;

        const bool unknownParsed = spokenloom::speech::parseLlamaCppSpeechCapabilities(
            R"json({"default_generation_settings":{},"modalities":["text"]})json",
            capabilities,
            error);
        passed = check(
            unknownParsed && capabilities.metadataAvailable &&
                !capabilities.speechSupportKnown && !capabilities.speechCapable,
            "llama.cpp metadata without a voice list leaves speech capability unknown.") && passed;

        const bool malformedRejected = !spokenloom::speech::parseLlamaCppSpeechCapabilities(
            R"json({"voices":"not-an-array"})json",
            capabilities,
            error);
        passed = check(
            malformedRejected,
            "Malformed llama.cpp voice metadata is rejected safely.") && passed;

        const bool audioModelParsed =
            spokenloom::speech::parseLlamaCppModelSpeechCapabilities(
                R"json({"data":[{"id":"qwen3-tts","architecture":{"output_modalities":["text","audio"]}}]})json",
                L"qwen3-tts", capabilities, error);
        passed = check(
            audioModelParsed && capabilities.metadataAvailable &&
                capabilities.speechSupportKnown && capabilities.speechCapable &&
                capabilities.voices.empty(),
            "llama.cpp model metadata confirms audio output even when no named voices are published.") && passed;

        const bool textOnlyModelParsed =
            spokenloom::speech::parseLlamaCppModelSpeechCapabilities(
                R"json({"data":[{"id":"chat-model","architecture":{"output_modalities":["text"]}}]})json",
                L"chat-model", capabilities, error);
        passed = check(
            textOnlyModelParsed && capabilities.speechSupportKnown &&
                !capabilities.speechCapable,
            "llama.cpp model metadata explicitly distinguishes a text-only model.") && passed;

        const bool unrelatedModelRemainsUnknown =
            spokenloom::speech::parseLlamaCppModelSpeechCapabilities(
                R"json({"data":[{"id":"other-model","architecture":{"output_modalities":["text"]}}]})json",
                L"qwen3-tts", capabilities, error);
        passed = check(
            unrelatedModelRemainsUnknown && capabilities.metadataAvailable &&
                !capabilities.speechSupportKnown,
            "Missing selected-model metadata does not infer speech capability.") && passed;

        const bool malformedModalitiesRejected =
            !spokenloom::speech::parseLlamaCppModelSpeechCapabilities(
                R"json({"data":[{"id":"qwen3-tts","architecture":{"output_modalities":"audio"}}]})json",
                L"qwen3-tts", capabilities, error);
        passed = check(
            malformedModalitiesRejected,
            "Malformed llama.cpp output-modality metadata is rejected safely.") && passed;
    }

    {
        FakeDiscoveryServer server(
            R"json({"object":"list","data":[{"id":"phonon"},{"id":"gemma4:e2b"}]})json",
            R"json({"capabilities":["completion","speech"],"voices":["default","Zoey","Freya"]})json",
            R"json({"voices":["female","male","default"]})json");
        passed = check(
            server.valid(),
            "Create a local fake model-discovery endpoint.") && passed;

        if (server.valid()) {
            const std::wstring baseUrl =
                L"http://127.0.0.1:" + std::to_wstring(server.port()) + L"/v1";
            std::vector<std::wstring> models;
            std::wstring discoveryError;
            const bool listed = spokenloom::speech::discoverOpenAiCompatibleModels(
                baseUrl, L"", models, discoveryError);
            passed = check(
                listed && models.size() == 2U &&
                    models[0] == L"phonon" && models[1] == L"gemma4:e2b",
                "The live discovery client retrieves model identifiers from GET /v1/models.") && passed;

            spokenloom::speech::OllamaSpeechCapabilities capabilities;
            const bool inspected = spokenloom::speech::queryOllamaSpeechCapabilities(
                baseUrl, L"phonon", L"", capabilities, discoveryError);
            passed = check(
                inspected && capabilities.speechSupportKnown &&
                    capabilities.speechCapable &&
                    capabilities.voices.size() == 3U,
                "The live discovery client reads Ollama speech capability and voices from POST /api/show.") && passed;

            spokenloom::speech::LlamaCppSpeechCapabilities llamaCapabilities;
            const bool llamaInspected =
                spokenloom::speech::queryLlamaCppSpeechCapabilities(
                    baseUrl, L"phonon", L"", llamaCapabilities, discoveryError);
            passed = check(
                llamaInspected &&
                    llamaCapabilities.metadataAvailable &&
                    llamaCapabilities.speechSupportKnown &&
                    llamaCapabilities.speechCapable &&
                    llamaCapabilities.voices.size() == 3U,
                "The llama.cpp-compatible discovery client reads the model's explicit TTS voices from GET /props.") && passed;

            const auto paths = server.requestPaths();
            const auto bodies = server.requestBodies();
            passed = check(
                paths.size() == 3U &&
                    paths[0] == "/v1/models" &&
                    paths[1] == "/api/show" &&
                    paths[2] == "/props?model=phonon" &&
                    bodies.size() == 3U &&
                    bodies[1].find(R"json("model":"phonon")json") != std::string::npos,
                "Compatible model discovery uses /v1/models, Ollama /api/show and model-aware llama.cpp /props.") && passed;
        }
    }

    {
        FakeDiscoveryServer server(
            R"json({"object":"list","data":[{"id":"qwen3-tts","architecture":{"output_modalities":["text","audio"]}}]})json",
            "{}",
            "{}",
            2U);
        if (server.valid()) {
            const std::wstring baseUrl =
                L"http://127.0.0.1:" + std::to_wstring(server.port()) + L"/v1";
            spokenloom::speech::LlamaCppSpeechCapabilities capabilities;
            std::wstring discoveryError;
            const bool inspected =
                spokenloom::speech::queryLlamaCppSpeechCapabilities(
                    baseUrl, L"qwen3-tts", L"", capabilities, discoveryError);
            const auto paths = server.requestPaths();
            passed = check(
                inspected && capabilities.metadataAvailable &&
                    capabilities.speechSupportKnown && capabilities.speechCapable &&
                    capabilities.voices.empty() &&
                    paths.size() == 2U &&
                    paths[0] == "/props?model=qwen3-tts" &&
                    paths[1] == "/v1/models",
                "llama.cpp discovery falls back to /v1/models audio modalities when /props has no voice list.") && passed;
        }
    }

    {
        FakeDiscoveryServer server(
            R"json({"object":"list","data":[{"id":"qwen3-tts","architecture":{"output_modalities":["text","audio"]}}]})json",
            "{}",
            "{}",
            2U,
            404U);
        if (server.valid()) {
            const std::wstring baseUrl =
                L"http://127.0.0.1:" + std::to_wstring(server.port()) + L"/v1";
            spokenloom::speech::LlamaCppSpeechCapabilities capabilities;
            std::wstring discoveryError;
            const bool inspected =
                spokenloom::speech::queryLlamaCppSpeechCapabilities(
                    baseUrl, L"qwen3-tts", L"", capabilities, discoveryError);
            const auto paths = server.requestPaths();
            passed = check(
                inspected && capabilities.speechSupportKnown &&
                    capabilities.speechCapable && capabilities.voices.empty() &&
                    paths.size() == 2U &&
                    paths[0] == "/props?model=qwen3-tts" &&
                    paths[1] == "/v1/models",
                "llama.cpp discovery falls back to model output modalities when /props returns HTTP 404.") && passed;
        }
    }

    {
        std::vector<std::wstring> models;
        std::wstring discoveryError;
        passed = check(
            !spokenloom::speech::discoverOpenAiCompatibleModels(
                L"http://speech.example.com/v1", L"", models, discoveryError) &&
                !discoveryError.empty(),
            "Plain HTTP discovery to a non-loopback host is refused before connecting.") && passed;
    }

    {
        const std::wstring remoteBaseUrl = L"https://speech.example.com/v1";
        std::vector<std::wstring> models;
        spokenloom::speech::OllamaSpeechCapabilities ollamaCapabilities;
        spokenloom::speech::LlamaCppSpeechCapabilities llamaCapabilities;
        std::wstring discoveryError;

        const bool modelListBlocked =
            !spokenloom::speech::discoverOpenAiCompatibleModels(
                remoteBaseUrl, L"", models, discoveryError) &&
            discoveryError.find(L"API key") != std::wstring::npos;
        discoveryError.clear();

        const bool ollamaMetadataBlocked =
            !spokenloom::speech::queryOllamaSpeechCapabilities(
                remoteBaseUrl, L"speech-model", L"",
                ollamaCapabilities, discoveryError) &&
            discoveryError.find(L"API key") != std::wstring::npos;
        discoveryError.clear();

        const bool llamaMetadataBlocked =
            !spokenloom::speech::queryLlamaCppSpeechCapabilities(
                remoteBaseUrl, L"speech-model", L"",
                llamaCapabilities, discoveryError) &&
            discoveryError.find(L"API key") != std::wstring::npos;

        passed = check(
            modelListBlocked && ollamaMetadataBlocked && llamaMetadataBlocked,
            "Remote model-list, Ollama and llama.cpp discovery all require an API key before connecting.") && passed;
    }

    {
        FakeSpeechServer server;
        passed = check(
            server.valid(),
            "Create a local fake OpenAI-compatible speech endpoint.") && passed;

        if (server.valid()) {
            spokenloom::speech::OpenAiCompatibleSpeechSettings settings;
            settings.enabled = true;
            settings.baseUrl =
                L"http://127.0.0.1:" + std::to_wstring(server.port()) + L"/v1";
            settings.model = L"kokoro";
            settings.voice = L"bf_george";
            settings.sendSpeed = true;
            settings.speed = 0.9;

            spokenloom::speech::OpenAiCompatibleSpeechProvider provider(
                settings, L"local-test-key");
            CollectingPcmSink sink;
            std::atomic<std::size_t> progressCharacters{0U};
            spokenloom::speech::SpeechRequest request{
                {48'000U,
                 spokenloom::audio::ChannelLayout::Stereo,
                 spokenloom::audio::SampleFormat::Signed16BitInteger},
                0,
                [&](std::size_t completed, std::size_t) {
                    progressCharacters.store(completed);
                }};

            std::string error;
            const bool generated = provider.generate(
                L"Hello from the local fake speech service.",
                request,
                sink,
                std::stop_token{},
                error);

            passed = check(
                generated,
                "The provider downloads and decodes a WAV response.") && passed;
            passed = check(
                server.receivedRequest() &&
                    server.requestPath() == "/v1/audio/speech" &&
                    server.requestBody().find(R"json("model":"kokoro")json") != std::string::npos &&
                    server.requestBody().find(R"json("voice":"bf_george")json") != std::string::npos &&
                    server.requestBody().find(R"json("speed":0.9)json") != std::string::npos,
                "The provider sends the expected route and model/voice/speed JSON.") && passed;
            passed = check(
                sink.formatReceived_ &&
                    sink.format_.sampleRateHz == 48'000U &&
                    sink.format_.channels == spokenloom::audio::ChannelLayout::Stereo &&
                    !sink.samples_.empty() &&
                    sink.samples_.size() % 2U == 0U,
                "Media Foundation converts WAV audio to selected 48 kHz stereo PCM.") && passed;
            passed = check(
                progressCharacters.load() > 0U,
                "Text progress is reported after a rendered segment.") && passed;
        }
    }

    {
        FakeSpeechServer server(200U, 0U, makeStreamingTestWav());
        if (server.valid()) {
            spokenloom::speech::OpenAiCompatibleSpeechSettings settings;
            settings.enabled = true;
            settings.baseUrl =
                L"http://127.0.0.1:" + std::to_wstring(server.port()) + L"/v1";
            settings.model = L"phonon";
            settings.voice = L"default";
            spokenloom::speech::OpenAiCompatibleSpeechProvider provider(settings, {});
            CollectingPcmSink sink;
            spokenloom::speech::SpeechRequest request{
                {24'000U, spokenloom::audio::ChannelLayout::Mono,
                    spokenloom::audio::SampleFormat::Signed16BitInteger},
                0,
                {}};
            std::string error;
            const bool generated = provider.generate(
                L"Decode an Ollama-style streamed WAV response.",
                request, sink, std::stop_token{}, error);
            passed = check(
                generated && !sink.samples_.empty(),
                "The provider decodes WAV responses with unknown-length RIFF and data fields used by Ollama and llama.cpp.") && passed;
        }
    }

    {
        auto malformedWav = makeTestWav();
        std::memcpy(malformedWav.data(), "JUNK", 4U);
        FakeSpeechServer server(200U, 0U, std::move(malformedWav));
        if (server.valid()) {
            spokenloom::speech::OpenAiCompatibleSpeechSettings settings;
            settings.enabled = true;
            settings.baseUrl =
                L"http://127.0.0.1:" + std::to_wstring(server.port()) + L"/v1";
            settings.model = L"kokoro";
            settings.voice = L"af_heart";
            spokenloom::speech::OpenAiCompatibleSpeechProvider provider(settings, {});
            CollectingPcmSink sink;
            spokenloom::speech::SpeechRequest request{
                {24'000U, spokenloom::audio::ChannelLayout::Mono,
                    spokenloom::audio::SampleFormat::Signed16BitInteger},
                0,
                {}};
            std::string error;
            const bool generated = provider.generate(
                L"Reject a response that is not a WAV file.",
                request, sink, std::stop_token{}, error);
            passed = check(
                !generated && error.find("RIFF/WAVE") != std::string::npos,
                "A successful HTTP response with a non-WAV body is rejected with a clear format error.") && passed;
        }
    }

    {
        FakeSpeechServer server(200U, 0U, makeEmptyTestWav());
        if (server.valid()) {
            spokenloom::speech::OpenAiCompatibleSpeechSettings settings;
            settings.enabled = true;
            settings.baseUrl =
                L"http://127.0.0.1:" + std::to_wstring(server.port()) + L"/v1";
            settings.model = L"kokoro";
            settings.voice = L"af_heart";
            spokenloom::speech::OpenAiCompatibleSpeechProvider provider(settings, {});
            CollectingPcmSink sink;
            spokenloom::speech::SpeechRequest request{
                {24'000U, spokenloom::audio::ChannelLayout::Mono,
                    spokenloom::audio::SampleFormat::Signed16BitInteger},
                0,
                {}};
            std::string error;
            const bool generated = provider.generate(
                L"Reject an empty WAV audio stream.",
                request, sink, std::stop_token{}, error);
            passed = check(
                !generated && !error.empty() && sink.samples_.empty(),
                "A structurally valid WAV response that decodes no PCM samples cannot report success.") && passed;
        }
    }

    {
        FakeSpeechServer server(302U);
        if (server.valid()) {
            spokenloom::speech::OpenAiCompatibleSpeechSettings settings;
            settings.enabled = true;
            settings.baseUrl =
                L"http://127.0.0.1:" + std::to_wstring(server.port()) + L"/v1";
            settings.model = L"kokoro";
            settings.voice = L"af_heart";

            spokenloom::speech::OpenAiCompatibleSpeechProvider provider(settings, {});
            CollectingPcmSink sink;
            spokenloom::speech::SpeechRequest request{
                {24'000U, spokenloom::audio::ChannelLayout::Mono,
                    spokenloom::audio::SampleFormat::Signed16BitInteger},
                0,
                {}};
            std::string error;
            const bool generated = provider.generate(
                L"Do not forward this text to a redirect target.",
                request, sink, std::stop_token{}, error);
            passed = check(
                !generated && error.find("302") != std::string::npos,
                "Speech requests reject HTTP redirects without following the Location header.") && passed;
        }
    }

    {
        FakeSpeechServer server(401U);
        if (server.valid()) {
            spokenloom::speech::OpenAiCompatibleSpeechSettings settings;
            settings.enabled = true;
            settings.baseUrl =
                L"http://127.0.0.1:" + std::to_wstring(server.port()) + L"/v1";
            settings.model = L"kokoro";
            settings.voice = L"af_heart";

            spokenloom::speech::OpenAiCompatibleSpeechProvider provider(settings, {});
            CollectingPcmSink sink;
            spokenloom::speech::SpeechRequest request{
                {24'000U, spokenloom::audio::ChannelLayout::Mono,
                    spokenloom::audio::SampleFormat::Signed16BitInteger},
                0,
                {}};
            std::string error;
            const bool generated = provider.generate(
                L"Hello.", request, sink, std::stop_token{}, error);
            passed = check(
                !generated && error.find("401") != std::string::npos,
                "HTTP authentication failures return a clear error.") && passed;
        }
    }

    {
        FakeSpeechServer server(200U, 1500U);
        if (server.valid()) {
            spokenloom::speech::OpenAiCompatibleSpeechSettings settings;
            settings.enabled = true;
            settings.baseUrl =
                L"http://127.0.0.1:" + std::to_wstring(server.port()) + L"/v1";
            settings.model = L"kokoro";
            settings.voice = L"af_heart";

            spokenloom::speech::OpenAiCompatibleSpeechProvider provider(settings, {});
            CollectingPcmSink sink;
            spokenloom::speech::SpeechRequest request{
                {24'000U, spokenloom::audio::ChannelLayout::Mono,
                    spokenloom::audio::SampleFormat::Signed16BitInteger},
                0,
                {}};
            std::stop_source stop;
            std::string error;
            std::atomic<bool> generated{true};
            std::thread worker([&]() {
                generated.store(provider.generate(
                    L"Cancel this local request.",
                    request,
                    sink,
                    stop.get_token(),
                    error));
            });

            const ULONGLONG deadline = GetTickCount64() + 1000U;
            while (!server.receivedRequest() && GetTickCount64() < deadline) {
                Sleep(10);
            }
            stop.request_stop();
            worker.join();
            passed = check(
                server.receivedRequest() &&
                    !generated.load() &&
                    error == "Conversion cancelled.",
                "Cancelling a pending HTTP request closes it promptly.") && passed;
        }
    }


    {
        FakeSpeechServer server;
        const auto destination =
            std::filesystem::temp_directory_path() /
            (L"Spokenloom-OpenAI-Compatible-" +
             std::to_wstring(GetCurrentProcessId()) + L".mp3");
        std::error_code fileError;
        std::filesystem::remove(destination, fileError);

        if (!server.valid()) {
            passed = check(
                false,
                "Create the local endpoint for the end-to-end MP3 provider test.") && passed;
        } else {
            spokenloom::speech::OpenAiCompatibleSpeechSettings settings;
            settings.enabled = true;
            settings.baseUrl =
                L"http://127.0.0.1:" + std::to_wstring(server.port()) + L"/v1";
            settings.model = L"kokoro";
            settings.voice = L"bf_george";

            spokenloom::speech::OpenAiCompatibleSpeechProvider provider(settings, {});
            spokenloom::audio::EncoderSettings encoderSettings;
            encoderSettings.outputContainer =
                spokenloom::audio::OutputContainer::Mp3;
            encoderSettings.outputChannels =
                spokenloom::audio::ChannelLayout::Mono;
            encoderSettings.outputSampleRateHz = 48'000U;
            encoderSettings.targetBitrateBps = 128'000U;

            spokenloom::audio::ConversionMetrics metrics{};
            std::string error;
            const bool generated = spokenloom::audio::createSpeechProviderMp3(
                provider,
                L"End-to-end OpenAI-compatible MP3 test.",
                destination,
                encoderSettings,
                0,
                std::stop_token{},
                {},
                error,
                &metrics);
            const bool validFile = generated &&
                std::filesystem::exists(destination, fileError) &&
                !fileError &&
                std::filesystem::file_size(destination, fileError) > 128U &&
                !fileError;
            passed = check(
                validFile,
                generated
                    ? "A local compatible speech response produces a finished MP3 file through the shared encoder."
                    : "The local compatible speech response produces a finished MP3 file through the shared encoder.") && passed;
            passed = check(
                generated && metrics.generatedAudioDuration.count() > 0,
                "The MP3 provider path records generated playable-audio duration.") && passed;
            std::filesystem::remove(destination, fileError);
        }
    }

    {
        FakeSpeechServer server;
        const auto destination =
            std::filesystem::temp_directory_path() /
            (L"Spokenloom-OpenAI-Compatible-" +
             std::to_wstring(GetCurrentProcessId()) + L".opus");
        std::error_code fileError;
        std::filesystem::remove(destination, fileError);

        if (!server.valid()) {
            passed = check(
                false,
                "Create the local endpoint for the end-to-end Opus provider test.") && passed;
        } else {
            spokenloom::speech::OpenAiCompatibleSpeechSettings settings;
            settings.enabled = true;
            settings.baseUrl =
                L"http://127.0.0.1:" + std::to_wstring(server.port()) + L"/v1";
            settings.model = L"kokoro";
            settings.voice = L"bf_george";

            spokenloom::speech::OpenAiCompatibleSpeechProvider provider(settings, {});
            spokenloom::audio::EncoderSettings encoderSettings;
            encoderSettings.outputContainer =
                spokenloom::audio::OutputContainer::OggOpus;
            encoderSettings.outputChannels =
                spokenloom::audio::ChannelLayout::Mono;
            encoderSettings.outputSampleRateHz = 48'000U;
            encoderSettings.targetBitrateBps = 64'000U;

            spokenloom::audio::ConversionMetrics metrics{};
            std::string error;
            const bool generated = spokenloom::audio::createSpeechProviderOpus(
                provider,
                L"End-to-end OpenAI-compatible Opus test.",
                destination,
                encoderSettings,
                0,
                std::stop_token{},
                {},
                error,
                &metrics);
            bool hasOggHeader = false;
            if (generated &&
                std::filesystem::exists(destination, fileError) &&
                !fileError) {
                std::ifstream input(destination, std::ios::binary);
                char signature[4]{};
                input.read(signature, sizeof(signature));
                hasOggHeader = input.gcount() == 4 &&
                    std::string(signature, sizeof(signature)) == "OggS" &&
                    std::filesystem::file_size(destination, fileError) > 128U &&
                    !fileError;
            }
            passed = check(
                hasOggHeader,
                "A local compatible speech response produces a finished Ogg Opus file through the shared encoder.") && passed;
            passed = check(
                generated && metrics.generatedAudioDuration.count() > 0,
                "The Opus provider path records generated playable-audio duration.") && passed;
            std::filesystem::remove(destination, fileError);
        }
    }

    WSACleanup();
    return passed;
}

bool check(bool passed, const char* message) {
    if (!passed) {
        std::cerr << "FAIL: " << message << "\n";
        return false;
    }
    std::cout << "PASS: " << message << "\n";
    return true;
}

} // namespace

int main() {
    using namespace spokenloom::speech;

    try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
    } catch (const winrt::hresult_error& exception) {
        (void)exception;
        std::cerr << "FAIL: Could not initialise WinRT for metadata tests.\n";
        return 1;
    }

    bool passed = true;

    std::vector<std::wstring> discoveredModels;
    std::wstring discoveryError;
    constexpr std::string_view modelListJson =
        R"json({"object":"list","data":[{"id":"phonon","object":"model"},{"id":"gemma4:e2b","object":"model"},{"id":"phonon","object":"model"}]})json";
    passed = check(
        parseOpenAiCompatibleModelList(
            modelListJson, discoveredModels, discoveryError) &&
            discoveredModels.size() == 2U &&
            discoveredModels[0] == L"phonon" &&
            discoveredModels[1] == L"gemma4:e2b",
        "The generic model-list parser extracts model IDs and removes duplicates.") && passed;

    passed = check(
        !parseOpenAiCompatibleModelList(
            R"json({"object":"list","data":[{"object":"model"}]})json",
            discoveredModels,
            discoveryError) &&
            !discoveryError.empty(),
        "Malformed model entries are rejected instead of creating false model choices.") && passed;

    std::vector<std::wstring> ollamaTagModels;
    constexpr std::string_view ollamaTagsJson =
        R"json({"models":[{"name":"phonon:latest","model":"phonon:latest"},{"name":"gemma4:e2b","model":"gemma4:e2b"},{"name":"phonon:latest"}]})json";
    passed = check(
        parseOllamaInstalledModels(ollamaTagsJson, ollamaTagModels, discoveryError) &&
            ollamaTagModels.size() == 2U &&
            ollamaTagModels[0] == L"phonon:latest" &&
            ollamaTagModels[1] == L"gemma4:e2b",
        "Ollama tag discovery returns installed model names without duplicates.") && passed;

    passed = check(
        !parseOllamaInstalledModels(
            R"json({"models":"phonon"})json",
            ollamaTagModels,
            discoveryError) &&
            !discoveryError.empty(),
        "Malformed Ollama tag responses are rejected.") && passed;

    OllamaSpeechCapabilities ollamaCapabilities;
    constexpr std::string_view speechModelJson =
        R"json({"capabilities":["completion","tools","speech"],"voices":["Zoey","Freya","default"]})json";
    passed = check(
        parseOllamaSpeechCapabilities(
            speechModelJson, ollamaCapabilities, discoveryError) &&
            ollamaCapabilities.metadataAvailable &&
            ollamaCapabilities.speechSupportKnown &&
            ollamaCapabilities.speechCapable &&
            ollamaCapabilities.supportsWav &&
            ollamaCapabilities.supportsPcm &&
            !ollamaCapabilities.supportsAdjustableSpeed &&
            ollamaCapabilities.fixedSpeed == 1.0 &&
            ollamaCapabilities.voices.size() == 3U,
        "Ollama speech metadata identifies speech capability, voices, formats and fixed speed.") && passed;

    constexpr std::string_view chatModelJson =
        R"json({"capabilities":["completion","tools"]})json";
    passed = check(
        parseOllamaSpeechCapabilities(
            chatModelJson, ollamaCapabilities, discoveryError) &&
            ollamaCapabilities.speechSupportKnown &&
            !ollamaCapabilities.speechCapable &&
            !ollamaCapabilities.supportsWav &&
            ollamaCapabilities.voices.empty(),
        "A non-speech Ollama model is not mistaken for a speech model.") && passed;

    constexpr std::string_view unknownMetadataJson =
        R"json({"modelfile":"FROM example"})json";
    passed = check(
        parseOllamaSpeechCapabilities(
            unknownMetadataJson, ollamaCapabilities, discoveryError) &&
            ollamaCapabilities.metadataAvailable &&
            !ollamaCapabilities.speechSupportKnown &&
            !ollamaCapabilities.speechCapable,
        "Missing capability metadata remains unknown, not falsely unsupported or supported.") && passed;

    passed = check(
        !parseOllamaSpeechCapabilities(
            R"json({"capabilities":"speech"})json",
            ollamaCapabilities,
            discoveryError) &&
            !discoveryError.empty(),
        "Invalid capability metadata is rejected with a useful error.") && passed;

    OpenAiCompatibleSpeechSettings settings;
    settings.baseUrl = L"https://api.openai.com/v1";
    settings.model = L"model-that-does-not-need-to-be-in-a-built-in-list";
    settings.voice = L"voice_british_01";
    settings.instructions = L"Read clearly, with a gentle British accent.";
    settings.sendSpeed = true;
    settings.speed = 0.85;

    OpenAiCompatibleEndpoint endpoint;
    std::wstring error;
    passed = check(
        resolveOpenAiCompatibleEndpoint(settings.baseUrl, endpoint, error) &&
            endpoint.host == L"api.openai.com" &&
            endpoint.path == L"/v1/audio/speech" &&
            endpoint.requestFlags != 0 &&
            !endpoint.directConnection,
        "HTTPS public endpoints retain normal proxy routing.") && passed;

    std::string body;
    const std::wstring input =
        LR"input(Quote: "hello". Path: C:\Books\one. New line:
Café.)input";
    passed = check(
        buildOpenAiCompatibleSpeechRequest(settings, input, body, error),
        "A request with model, voice, speed and instructions can be built.") && passed;
    passed = check(
        body.find(R"json("model":"model-that-does-not-need-to-be-in-a-built-in-list")json") != std::string::npos &&
            body.find(R"json("voice":"voice_british_01")json") != std::string::npos &&
            body.find(R"json("response_format":"wav")json") != std::string::npos &&
            body.find(R"json("speed":0.85)json") != std::string::npos,
        "The request uses configurable model/voice and includes WAV plus optional speed.") && passed;
    passed = check(
        body.find(R"json(\"hello\")json") != std::string::npos &&
            body.find(R"json(C:\\Books)json") != std::string::npos &&
            body.find(R"json(\n)json") != std::string::npos &&
            body.find("Caf\xC3\xA9") != std::string::npos,
        "Quotes, backslashes, newlines and UTF-8 text are escaped safely.") && passed;

    settings.baseUrl = L"http://127.0.0.1:8880/v1";
    passed = check(
        resolveOpenAiCompatibleEndpoint(settings.baseUrl, endpoint, error) &&
            endpoint.host == L"127.0.0.1" &&
            endpoint.path == L"/v1/audio/speech" &&
            endpoint.requestFlags == 0 &&
            endpoint.directConnection,
        "Plain HTTP is accepted and connected directly for a loopback local service.") && passed;

    settings.baseUrl = L"http://192.168.1.42:11434/v1";
    passed = check(
        resolveOpenAiCompatibleEndpoint(settings.baseUrl, endpoint, error) &&
            endpoint.host == L"192.168.1.42" &&
            endpoint.requestFlags == 0 &&
            endpoint.directConnection,
        "Plain HTTP is accepted and connected directly for a private LAN address.") && passed;

    settings.baseUrl = L"http://10.0.0.8:11434/v1";
    passed = check(
        resolveOpenAiCompatibleEndpoint(settings.baseUrl, endpoint, error),
        "Plain HTTP is accepted for private 10/8 addresses.") && passed;

    settings.baseUrl = L"http://speech.example.com/v1";
    passed = check(
        !resolveOpenAiCompatibleEndpoint(settings.baseUrl, endpoint, error) &&
            !error.empty(),
        "Plain HTTP to an unclassified hostname is refused as a remote endpoint.") && passed;

    settings.baseUrl = L"http://8.8.8.8:11434/v1";
    passed = check(
        !resolveOpenAiCompatibleEndpoint(settings.baseUrl, endpoint, error),
        "Plain HTTP to a public IP address is refused.") && passed;

    passed = check(
        classifyOpenAiCompatibleHost(L"localhost") == OpenAiCompatibleNetworkScope::Loopback &&
            classifyOpenAiCompatibleHost(L"127.4.5.6") == OpenAiCompatibleNetworkScope::Loopback &&
            classifyOpenAiCompatibleHost(L"192.168.1.42") == OpenAiCompatibleNetworkScope::PrivateNetwork &&
            classifyOpenAiCompatibleHost(L"172.31.255.254") == OpenAiCompatibleNetworkScope::PrivateNetwork &&
            classifyOpenAiCompatibleHost(L"172.32.0.1") == OpenAiCompatibleNetworkScope::PublicNetwork &&
            classifyOpenAiCompatibleHost(L"fc00::1") == OpenAiCompatibleNetworkScope::PrivateNetwork &&
            classifyOpenAiCompatibleHost(L"8.8.8.8") == OpenAiCompatibleNetworkScope::PublicNetwork &&
            classifyOpenAiCompatibleHost(L"tts.example.com") == OpenAiCompatibleNetworkScope::UnclassifiedHost,
        "Loopback, private LAN, public IP and unresolved hostname scopes are distinguished.") && passed;

    settings.baseUrl = L"https://api.example.com/v1?token=leak";
    passed = check(
        !resolveOpenAiCompatibleEndpoint(settings.baseUrl, endpoint, error),
        "Query strings and embedded URL credentials are refused.") && passed;

    settings.baseUrl = L"https://api.example.com/v1";
    settings.sendSpeed = false;
    passed = check(
        buildOpenAiCompatibleSpeechRequest(settings, L"Hello.", body, error) &&
            body.find(R"json("speed")json") == std::string::npos,
        "Speed is omitted unless the user enables the optional parameter.") && passed;

    settings.voice.clear();
    passed = check(
        buildOpenAiCompatibleSpeechRequest(settings, L"Use the model's default voice.", body, error) &&
            body.find(R"json("voice")json") == std::string::npos,
        "An empty optional voice is omitted so the TTS server can use its own default.") && passed;
    settings.voice = L"voice_british_01";

    settings.sendSpeed = true;
    settings.speed = 9.0;
    passed = check(
        !buildOpenAiCompatibleSpeechRequest(settings, L"Hello.", body, error),
        "Unsupported speed values are rejected before a network request.") && passed;

    settings.sendSpeed = false;
    settings.speed = 1.0;
    passed = check(
        !buildOpenAiCompatibleSpeechRequest(
            settings,
            std::wstring(4097U, L'x'),
            body,
            error),
        "Requests beyond the 4096-character compatibility limit are rejected.") && passed;

    passed = runOpenAiCompatibleRuntimeTests() && passed;

    if (!passed) return 1;
    std::cout << "PASS: OpenAI-compatible speech runtime tests succeeded.\n";
    winrt::uninit_apartment();
    return 0;
}

