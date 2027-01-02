#include "OpenAiCompatibleDiscovery.h"
#include "OpenAiCompatibleRequest.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <winhttp.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/base.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <limits>
#include <map>
#include <mutex>
#include <utility>
#include <string>
#include <thread>
#include <cwctype>
#include <cwchar>

namespace spokenloom::speech {
namespace {

constexpr std::size_t kMaximumMetadataBytes = 2U * 1024U * 1024U;

bool utf8ToWide(std::string_view input, std::wstring& output) {
    output.clear();
    if (input.empty() ||
        input.size() > kMaximumMetadataBytes ||
        input.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)())) {
        return false;
    }

    const int inputLength = static_cast<int>(input.size());
    const int required = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS,
        input.data(), inputLength,
        nullptr, 0);
    if (required <= 0) return false;

    output.resize(static_cast<std::size_t>(required));
    return MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS,
        input.data(), inputLength,
        output.data(), required) == required;
}

std::wstring winrtError(const winrt::hresult_error& exception) {
    std::wstring error = L"The speech service returned invalid JSON metadata.";
    const std::wstring detail = exception.message().c_str();
    if (!detail.empty()) {
        error += L" ";
        error += detail;
    }
    return error;
}

bool isStringArray(
    const winrt::Windows::Data::Json::JsonValue& value,
    std::vector<std::wstring>& strings) {

    using winrt::Windows::Data::Json::JsonValueType;
    if (value.ValueType() != JsonValueType::Array) return false;

    const auto items = value.GetArray();
    for (const auto& item : items) {
        if (item.ValueType() != JsonValueType::String) return false;
        const std::wstring entry = item.GetString().c_str();
        if (!entry.empty() &&
            std::find(strings.begin(), strings.end(), entry) == strings.end()) {
            strings.push_back(entry);
        }
    }
    return true;
}

} // namespace

bool parseOpenAiCompatibleModelList(
    std::string_view utf8Json,
    std::vector<std::wstring>& modelIds,
    std::wstring& error) {

    modelIds.clear();
    error.clear();

    std::wstring json;
    if (!utf8ToWide(utf8Json, json)) {
        error = L"The model-list response is empty, too large, or not valid UTF-8.";
        return false;
    }

    try {
        using namespace winrt::Windows::Data::Json;
        const JsonObject root = JsonObject::Parse(winrt::hstring(json));
        if (!root.HasKey(L"data") ||
            root.GetNamedValue(L"data").ValueType() != JsonValueType::Array) {
            error = L"The model-list response does not contain a data array.";
            return false;
        }

        const JsonArray items = root.GetNamedArray(L"data");
        for (const auto& item : items) {
            if (item.ValueType() != JsonValueType::Object) {
                error = L"The model-list response contains an invalid model entry.";
                modelIds.clear();
                return false;
            }

            const JsonObject model = item.GetObject();
            if (!model.HasKey(L"id") ||
                model.GetNamedValue(L"id").ValueType() != JsonValueType::String) {
                error = L"A model-list entry is missing its string ID.";
                modelIds.clear();
                return false;
            }

            const std::wstring id = model.GetNamedString(L"id").c_str();
            if (id.empty()) {
                error = L"The model-list response contains an empty model ID.";
                modelIds.clear();
                return false;
            }
            if (std::find(modelIds.begin(), modelIds.end(), id) == modelIds.end()) {
                modelIds.push_back(id);
            }
        }
        return true;
    } catch (const winrt::hresult_error& exception) {
        modelIds.clear();
        error = winrtError(exception);
        return false;
    } catch (...) {
        modelIds.clear();
        error = L"The speech service model-list metadata could not be parsed.";
        return false;
    }
}

bool parseOllamaInstalledModels(
    std::string_view utf8Json,
    std::vector<std::wstring>& modelIds,
    std::wstring& error) {

    modelIds.clear();
    error.clear();

    std::wstring json;
    if (!utf8ToWide(utf8Json, json)) {
        error = L"The Ollama model list is empty, too large, or not valid UTF-8.";
        return false;
    }

    try {
        using namespace winrt::Windows::Data::Json;
        const JsonObject root = JsonObject::Parse(winrt::hstring(json));
        if (!root.HasKey(L"models") ||
            root.GetNamedValue(L"models").ValueType() != JsonValueType::Array) {
            error = L"The Ollama response does not contain a models array.";
            return false;
        }

        const JsonArray items = root.GetNamedArray(L"models");
        for (const auto& item : items) {
            if (item.ValueType() != JsonValueType::Object) continue;
            const JsonObject model = item.GetObject();
            std::wstring id;
            if (model.HasKey(L"name") &&
                model.GetNamedValue(L"name").ValueType() == JsonValueType::String) {
                id = model.GetNamedString(L"name").c_str();
            } else if (model.HasKey(L"model") &&
                       model.GetNamedValue(L"model").ValueType() == JsonValueType::String) {
                id = model.GetNamedString(L"model").c_str();
            }
            if (!id.empty() &&
                std::find(modelIds.begin(), modelIds.end(), id) == modelIds.end()) {
                modelIds.push_back(std::move(id));
            }
        }
        return true;
    } catch (const winrt::hresult_error& exception) {
        modelIds.clear();
        error = winrtError(exception);
        return false;
    } catch (...) {
        modelIds.clear();
        error = L"The Ollama model-list response could not be parsed.";
        return false;
    }
}

bool parseOllamaSpeechCapabilities(
    std::string_view utf8Json,
    OllamaSpeechCapabilities& capabilities,
    std::wstring& error) {

    capabilities = OllamaSpeechCapabilities{};
    error.clear();

    std::wstring json;
    if (!utf8ToWide(utf8Json, json)) {
        error = L"The Ollama model metadata is empty, too large, or not valid UTF-8.";
        return false;
    }

    try {
        using namespace winrt::Windows::Data::Json;
        const JsonObject root = JsonObject::Parse(winrt::hstring(json));
        capabilities.metadataAvailable = true;

        if (root.HasKey(L"capabilities")) {
            std::vector<std::wstring> names;
            if (!isStringArray(root.GetNamedValue(L"capabilities"), names)) {
                error = L"Ollama model capabilities must be a JSON string array.";
                capabilities = OllamaSpeechCapabilities{};
                return false;
            }
            capabilities.speechSupportKnown = true;
            capabilities.speechCapable =
                std::find(names.begin(), names.end(), L"speech") != names.end();
        }

        if (root.HasKey(L"voices") &&
            !isStringArray(root.GetNamedValue(L"voices"), capabilities.voices)) {
            error = L"Ollama model voices must be a JSON string array.";
            capabilities = OllamaSpeechCapabilities{};
            return false;
        }

        // Ollama's documented speech endpoint currently returns WAV or raw
        // 16-bit little-endian mono PCM at 24 kHz, and accepts speed=1 only.
        if (capabilities.speechCapable) {
            capabilities.supportsWav = true;
            capabilities.supportsPcm = true;
            capabilities.supportsAdjustableSpeed = false;
            capabilities.fixedSpeed = 1.0;
        }
        return true;
    } catch (const winrt::hresult_error& exception) {
        capabilities = OllamaSpeechCapabilities{};
        error = winrtError(exception);
        return false;
    } catch (...) {
        capabilities = OllamaSpeechCapabilities{};
        error = L"The Ollama model capability metadata could not be parsed.";
        return false;
    }
}


bool parseLlamaCppSpeechCapabilities(
    std::string_view utf8Json,
    LlamaCppSpeechCapabilities& capabilities,
    std::wstring& error) {

    capabilities = LlamaCppSpeechCapabilities{};
    error.clear();

    std::wstring json;
    if (!utf8ToWide(utf8Json, json)) {
        error = L"The llama.cpp server properties are empty, too large, or not valid UTF-8.";
        return false;
    }

    try {
        using namespace winrt::Windows::Data::Json;
        const JsonObject root = JsonObject::Parse(winrt::hstring(json));
        capabilities.metadataAvailable = true;

        // Current llama.cpp server builds publish a "voices" array in /props
        // when the loaded model exposes predefined TTS voices. Absence of this
        // property is inconclusive: keep capability unknown rather than
        // treating the model as chat-only or inventing a default voice.
        if (root.HasKey(L"voices")) {
            if (!isStringArray(
                    root.GetNamedValue(L"voices"), capabilities.voices)) {
                error = L"The llama.cpp server voices property must be a JSON string array.";
                capabilities = LlamaCppSpeechCapabilities{};
                return false;
            }
            if (!capabilities.voices.empty()) {
                capabilities.speechSupportKnown = true;
                capabilities.speechCapable = true;
            }
        }
        return true;
    } catch (const winrt::hresult_error& exception) {
        capabilities = LlamaCppSpeechCapabilities{};
        error = winrtError(exception);
        return false;
    } catch (...) {
        capabilities = LlamaCppSpeechCapabilities{};
        error = L"The llama.cpp server properties could not be parsed.";
        return false;
    }
}

bool parseLlamaCppModelSpeechCapabilities(
    std::string_view utf8Json,
    std::wstring_view modelId,
    LlamaCppSpeechCapabilities& capabilities,
    std::wstring& error) {

    capabilities = LlamaCppSpeechCapabilities{};
    error.clear();
    if (modelId.empty()) {
        error = L"Choose a model before checking its output modalities.";
        return false;
    }

    std::wstring json;
    if (!utf8ToWide(utf8Json, json)) {
        error = L"The llama.cpp model-list metadata is empty, too large, or not valid UTF-8.";
        return false;
    }

    try {
        using namespace winrt::Windows::Data::Json;
        const JsonObject root = JsonObject::Parse(winrt::hstring(json));
        if (!root.HasKey(L"data") ||
            root.GetNamedValue(L"data").ValueType() != JsonValueType::Array) {
            error = L"The llama.cpp model-list response does not contain a data array.";
            return false;
        }

        capabilities.metadataAvailable = true;
        const JsonArray models = root.GetNamedArray(L"data");
        for (const auto& item : models) {
            if (item.ValueType() != JsonValueType::Object) continue;
            const JsonObject model = item.GetObject();
            if (!model.HasKey(L"id") ||
                model.GetNamedValue(L"id").ValueType() != JsonValueType::String) {
                continue;
            }
            const std::wstring listedModelId =
                model.GetNamedString(L"id").c_str();
            if (listedModelId != modelId) continue;
            if (!model.HasKey(L"architecture")) return true;

            const JsonValue architectureValue = model.GetNamedValue(L"architecture");
            if (architectureValue.ValueType() != JsonValueType::Object) {
                error = L"The llama.cpp model architecture metadata must be a JSON object.";
                capabilities = LlamaCppSpeechCapabilities{};
                return false;
            }

            const JsonObject architecture = architectureValue.GetObject();
            if (!architecture.HasKey(L"output_modalities")) return true;

            std::vector<std::wstring> outputModalities;
            if (!isStringArray(
                    architecture.GetNamedValue(L"output_modalities"),
                    outputModalities)) {
                error = L"The llama.cpp output_modalities property must be a JSON string array.";
                capabilities = LlamaCppSpeechCapabilities{};
                return false;
            }

            capabilities.speechSupportKnown = true;
            capabilities.speechCapable =
                std::find(outputModalities.begin(), outputModalities.end(), L"audio") !=
                outputModalities.end();
            return true;
        }

        // A direct model endpoint or router may omit this model from the
        // response; absence is not evidence that the model cannot speak.
        return true;
    } catch (const winrt::hresult_error& exception) {
        capabilities = LlamaCppSpeechCapabilities{};
        error = winrtError(exception);
        return false;
    } catch (...) {
        capabilities = LlamaCppSpeechCapabilities{};
        error = L"The llama.cpp model output modalities could not be parsed.";
        return false;
    }
}


namespace {

constexpr std::size_t kMaximumHttpJsonBytes = 2U * 1024U * 1024U;

struct ServiceDiscoveryEndpoint {
    std::wstring host;
    unsigned short port{0};
    unsigned long requestFlags{0};
    bool directConnection{false};
    std::wstring modelsPath;
    std::wstring ollamaShowPath;
    std::wstring llamaPropsPath;
};

class UniqueInternetHandle final {
public:
    explicit UniqueInternetHandle(HINTERNET handle = nullptr) noexcept : handle_(handle) {}
    ~UniqueInternetHandle() { reset(); }
    UniqueInternetHandle(const UniqueInternetHandle&) = delete;
    UniqueInternetHandle& operator=(const UniqueInternetHandle&) = delete;
    [[nodiscard]] HINTERNET get() const noexcept { return handle_; }
    void reset(HINTERNET handle = nullptr) noexcept {
        if (handle_ != nullptr) WinHttpCloseHandle(handle_);
        handle_ = handle;
    }
private:
    HINTERNET handle_{nullptr};
};



bool resolveServiceDiscoveryEndpoint(
    const std::wstring& baseUrl,
    ServiceDiscoveryEndpoint& endpoint,
    std::wstring& error) {

    endpoint = {};
    error.clear();
    if (baseUrl.empty() || baseUrl.size() > static_cast<std::size_t>((std::numeric_limits<DWORD>::max)())) {
        error = L"Enter a valid speech service base URL first.";
        return false;
    }

    URL_COMPONENTS components{};
    components.dwStructSize = sizeof(components);
    components.dwSchemeLength = static_cast<DWORD>(-1);
    components.dwHostNameLength = static_cast<DWORD>(-1);
    components.dwUserNameLength = static_cast<DWORD>(-1);
    components.dwPasswordLength = static_cast<DWORD>(-1);
    components.dwUrlPathLength = static_cast<DWORD>(-1);
    components.dwExtraInfoLength = static_cast<DWORD>(-1);

    if (!WinHttpCrackUrl(
            baseUrl.c_str(),
            static_cast<DWORD>(baseUrl.size()),
            0,
            &components) ||
        components.dwHostNameLength == 0U ||
        components.lpszHostName == nullptr ||
        components.dwUserNameLength != 0U ||
        components.dwPasswordLength != 0U ||
        components.dwExtraInfoLength != 0U) {
        error = L"The service base URL must be a valid URL without embedded credentials, query strings or fragments.";
        return false;
    }

    const bool secure = components.nScheme == INTERNET_SCHEME_HTTPS;
    const bool plainHttp = components.nScheme == INTERNET_SCHEME_HTTP;
    const std::wstring host(components.lpszHostName, components.dwHostNameLength);
    const auto networkScope = classifyOpenAiCompatibleHost(host);
    if (!secure && (!plainHttp || !isLocalOpenAiCompatibleScope(networkScope))) {
        error = L"Use HTTPS for public or unclassified services. Plain HTTP is allowed for this PC or a private LAN/VPN address.";
        return false;
    }

    std::wstring basePath;
    if (components.dwUrlPathLength != 0U && components.lpszUrlPath != nullptr) {
        basePath.assign(components.lpszUrlPath, components.dwUrlPathLength);
    }
    while (!basePath.empty() && basePath.back() == L'/') basePath.pop_back();

    endpoint.host = host;
    endpoint.port = components.nPort;
    endpoint.requestFlags = secure ? WINHTTP_FLAG_SECURE : 0UL;
    endpoint.directConnection = isLocalOpenAiCompatibleScope(networkScope);
    endpoint.modelsPath = (basePath.empty() ? L"" : basePath) + L"/models";

    // The configured URL is the OpenAI-compatible base, commonly ending in
    // /v1. Ollama's native /api/show route sits at the server root.
    std::wstring ollamaRoot = basePath;
    if (ollamaRoot.size() >= 3U &&
        _wcsicmp(ollamaRoot.c_str() + ollamaRoot.size() - 3U, L"/v1") == 0) {
        ollamaRoot.resize(ollamaRoot.size() - 3U);
    }
    endpoint.ollamaShowPath = ollamaRoot + L"/api/show";
    endpoint.llamaPropsPath = ollamaRoot + L"/props";
    return true;
}

bool isSafeBearerKey(std::wstring_view apiKey) {
    return std::all_of(apiKey.begin(), apiKey.end(), [](wchar_t c) {
        return c >= 0x21 && c <= 0x7E;
    });
}

bool requestJson(
    const ServiceDiscoveryEndpoint& endpoint,
    const wchar_t* method,
    const std::wstring& path,
    std::wstring_view apiKey,
    std::string_view requestBody,
    std::string& responseBody,
    std::wstring& error,
    DWORD connectionTimeoutMs = 3000,
    bool directConnection = false,
    DWORD* responseStatus = nullptr) {

    responseBody.clear();
    error.clear();
    if (responseStatus != nullptr) *responseStatus = 0U;

    if (requiresOpenAiCompatibleApiKey(
            classifyOpenAiCompatibleHost(endpoint.host)) &&
        apiKey.empty()) {
        error =
            L"A public or unclassified remote speech service requires an API key. "
            L"Loopback and private LAN/VPN services may be used without one.";
        return false;
    }
    if (!apiKey.empty() && !isSafeBearerKey(apiKey)) {
        error = L"The saved API key contains characters that cannot be used safely in an HTTP header.";
        return false;
    }
    if (requestBody.size() > static_cast<std::size_t>((std::numeric_limits<DWORD>::max)())) {
        error = L"The service discovery request is too large.";
        return false;
    }

    UniqueInternetHandle session(WinHttpOpen(
        L"Spokenloom/0.1",
        directConnection ? WINHTTP_ACCESS_TYPE_NO_PROXY : WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0));
    if (session.get() == nullptr) {
        error = L"Windows could not start the HTTP session for service discovery.";
        return false;
    }
    (void)WinHttpSetTimeouts(session.get(), 3000, connectionTimeoutMs, 5000, connectionTimeoutMs);

    UniqueInternetHandle connection(WinHttpConnect(
        session.get(), endpoint.host.c_str(), endpoint.port, 0));
    if (connection.get() == nullptr) {
        error = L"Spokenloom could not connect to the configured speech service.";
        return false;
    }

    UniqueInternetHandle request(WinHttpOpenRequest(
        connection.get(),
        method,
        path.c_str(),
        nullptr,
        WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES,
        endpoint.requestFlags));
    if (request.get() == nullptr) {
        error = L"Windows could not create the service discovery request.";
        return false;
    }

    // Do not forward a saved bearer key to a redirect destination.
    DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    if (!WinHttpSetOption(
            request.get(),
            WINHTTP_OPTION_REDIRECT_POLICY,
            &redirectPolicy,
            sizeof(redirectPolicy))) {
        error = L"Windows could not disable automatic redirects for service discovery.";
        return false;
    }

    std::wstring headers = L"Accept: application/json\r\n";
    if (!apiKey.empty()) {
        headers += L"Authorization: Bearer ";
        headers.append(apiKey);
        headers += L"\r\n";
    }
    if (_wcsicmp(method, L"POST") == 0) {
        headers += L"Content-Type: application/json\r\n";
    }
    if (!WinHttpAddRequestHeaders(
            request.get(),
            headers.c_str(),
            static_cast<DWORD>(headers.size()),
            WINHTTP_ADDREQ_FLAG_ADD)) {
        error = L"Windows could not prepare the service discovery headers.";
        return false;
    }

    const DWORD bodyBytes = static_cast<DWORD>(requestBody.size());
    void* bodyPointer = requestBody.empty()
        ? WINHTTP_NO_REQUEST_DATA
        : const_cast<char*>(requestBody.data());
    if (!WinHttpSendRequest(
            request.get(),
            WINHTTP_NO_ADDITIONAL_HEADERS,
            0,
            bodyPointer,
            bodyBytes,
            bodyBytes,
            0)) {
        error = L"Windows could not send the service discovery request. Check the URL and service availability.";
        return false;
    }
    if (!WinHttpReceiveResponse(request.get(), nullptr)) {
        error = L"Windows could not receive the service discovery response.";
        return false;
    }

    DWORD status = 0;
    DWORD statusBytes = sizeof(status);
    if (!WinHttpQueryHeaders(
            request.get(),
            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX,
            &status,
            &statusBytes,
            WINHTTP_NO_HEADER_INDEX)) {
        error = L"Windows could not read the service discovery HTTP status.";
        return false;
    }
    if (responseStatus != nullptr) *responseStatus = status;
    if (status < 200U || status >= 300U) {
        error = L"The service discovery request returned HTTP status " +
            std::to_wstring(status) + L".";
        return false;
    }

    for (;;) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request.get(), &available)) {
            error = L"Windows could not read the service discovery response.";
            responseBody.clear();
            return false;
        }
        if (available == 0U) break;
        if (available > kMaximumHttpJsonBytes - responseBody.size()) {
            error = L"The service discovery response exceeds the 2 MiB safety limit.";
            responseBody.clear();
            return false;
        }

        const std::size_t oldSize = responseBody.size();
        responseBody.resize(oldSize + available);
        DWORD received = 0;
        if (!WinHttpReadData(
                request.get(),
                responseBody.data() + oldSize,
                available,
                &received)) {
            error = L"Windows could not finish reading the service discovery response.";
            responseBody.clear();
            return false;
        }
        responseBody.resize(oldSize + received);
        if (received == 0U) break;
    }
    if (responseBody.empty()) {
        error = L"The speech service returned an empty discovery response.";
        return false;
    }
    return true;
}

bool wideToUtf8(std::wstring_view input, std::string& output) {
    output.clear();
    if (input.empty() ||
        input.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)())) {
        return false;
    }
    const int length = static_cast<int>(input.size());
    const int required = WideCharToMultiByte(
        CP_UTF8, WC_ERR_INVALID_CHARS, input.data(), length,
        nullptr, 0, nullptr, nullptr);
    if (required <= 0) return false;
    output.resize(static_cast<std::size_t>(required));
    return WideCharToMultiByte(
        CP_UTF8, WC_ERR_INVALID_CHARS, input.data(), length,
        output.data(), required, nullptr, nullptr) == required;
}

std::wstring encodeQueryValue(std::wstring_view value) {
    std::string utf8;
    if (!wideToUtf8(value, utf8)) return {};

    static constexpr char hex[] = "0123456789ABCDEF";
    std::wstring encoded;
    encoded.reserve(utf8.size() * 3U);
    for (const unsigned char c : utf8) {
        const bool unreserved =
            (c >= 'A' && c <= 'Z') ||
            (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~';
        if (unreserved) {
            encoded.push_back(static_cast<wchar_t>(c));
        } else {
            encoded.push_back(L'%');
            encoded.push_back(static_cast<wchar_t>(hex[(c >> 4U) & 0x0FU]));
            encoded.push_back(static_cast<wchar_t>(hex[c & 0x0FU]));
        }
    }
    return encoded;
}

bool makeModelRequestJson(std::wstring_view model, std::string& body) {
    std::string utf8;
    if (model.empty() || !wideToUtf8(model, utf8)) return false;
    body = "{\"model\":\"";
    for (const unsigned char c : utf8) {
        switch (c) {
        case '"': body += "\\\""; break;
        case '\\': body += "\\\\"; break;
        case '\b': body += "\\b"; break;
        case '\f': body += "\\f"; break;
        case '\n': body += "\\n"; break;
        case '\r': body += "\\r"; break;
        case '\t': body += "\\t"; break;
        default:
            if (c < 0x20U) return false;
            body.push_back(static_cast<char>(c));
            break;
        }
    }
    body += "\"}";
    return true;
}

} // namespace

namespace {

std::wstring ipv4ToWideString(std::uint32_t address) {
    return std::to_wstring((address >> 24U) & 0xFFU) + L"." +
        std::to_wstring((address >> 16U) & 0xFFU) + L"." +
        std::to_wstring((address >> 8U) & 0xFFU) + L"." +
        std::to_wstring(address & 0xFFU);
}

bool probeLocalOllamaHost(
    const std::wstring& host,
    DWORD timeoutMs,
    LocalOllamaService& service,
    bool isThisComputer = false) {

    service = {};
    ServiceDiscoveryEndpoint endpoint;
    endpoint.host = host;
    endpoint.port = 11434;
    endpoint.requestFlags = 0;

    std::string response;
    std::wstring requestError;
    if (!requestJson(
            endpoint, L"GET", L"/api/tags", {}, {}, response,
            requestError, timeoutMs, true)) {
        return false;
    }

    std::vector<std::wstring> models;
    std::wstring parseError;
    if (!parseOllamaInstalledModels(response, models, parseError)) return false;

    service.baseUrl = L"http://" + host + L":11434/v1";
    service.installedModels = std::move(models);
    service.isThisComputer = isThisComputer;
    return true;
}

} // namespace

bool detectLocalOllama(
    LocalOllamaService& service,
    bool& found,
    std::wstring& error) {

    service = {};
    found = false;
    error.clear();
    found = probeLocalOllamaHost(L"127.0.0.1", 650, service, true);
    return true;
}

bool scanLocalNetworkForOllama(
    std::vector<LocalOllamaService>& services,
    std::stop_token stopToken,
    std::wstring& error) {

    services.clear();
    error.clear();
    if (stopToken.stop_requested()) {
        error = L"Local-network scan cancelled.";
        return false;
    }

    ULONG bufferSize = 16U * 1024U;
    std::vector<unsigned char> adapterBuffer(bufferSize);
    ULONG adapterResult = GetAdaptersAddresses(
        AF_INET,
        GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
        nullptr,
        reinterpret_cast<IP_ADAPTER_ADDRESSES*>(adapterBuffer.data()),
        &bufferSize);
    if (adapterResult == ERROR_BUFFER_OVERFLOW) {
        adapterBuffer.resize(bufferSize);
        adapterResult = GetAdaptersAddresses(
            AF_INET,
            GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
            nullptr,
            reinterpret_cast<IP_ADAPTER_ADDRESSES*>(adapterBuffer.data()),
            &bufferSize);
    }
    if (adapterResult != NO_ERROR) {
        error = L"Windows could not enumerate active local-network adapters.";
        return false;
    }

    std::map<std::wstring, bool> candidateHosts;
    for (const auto* adapter =
             reinterpret_cast<const IP_ADAPTER_ADDRESSES*>(adapterBuffer.data());
         adapter != nullptr && candidateHosts.size() < 512U;
         adapter = adapter->Next) {

        if (stopToken.stop_requested()) {
            error = L"Local-network scan cancelled.";
            return false;
        }
        if (adapter->OperStatus != IfOperStatusUp ||
            (adapter->IfType != IF_TYPE_ETHERNET_CSMACD &&
             adapter->IfType != IF_TYPE_IEEE80211)) {
            continue;
        }

        for (const auto* unicast = adapter->FirstUnicastAddress;
             unicast != nullptr && candidateHosts.size() < 512U;
             unicast = unicast->Next) {

            if (unicast->Address.lpSockaddr == nullptr ||
                unicast->Address.lpSockaddr->sa_family != AF_INET) {
                continue;
            }
            const auto* socketAddress =
                reinterpret_cast<const SOCKADDR_IN*>(unicast->Address.lpSockaddr);
            const std::uint32_t address = ntohl(socketAddress->sin_addr.s_addr);
            const unsigned int firstOctet = (address >> 24U) & 0xFFU;
            if (address == 0U || firstOctet == 127U || firstOctet >= 224U) continue;

            // Lantern-style bounded discovery: for networks wider than /24,
            // scan only the /24 slice containing this device. Never sweep a
            // large corporate subnet or the public internet.
            const unsigned int prefix = (std::max)(
                24U, static_cast<unsigned int>(unicast->OnLinkPrefixLength));
            if (prefix > 30U) continue;
            const std::uint32_t mask = 0xFFFFFFFFU << (32U - prefix);
            const std::uint32_t network = address & mask;
            const std::uint32_t broadcast = network | ~mask;
            for (std::uint32_t candidate = network + 1U;
                 candidate < broadcast && candidateHosts.size() < 512U;
                 ++candidate) {
                const std::wstring host = ipv4ToWideString(candidate);
                auto [entry, inserted] = candidateHosts.try_emplace(host, false);
                (void)inserted;
                if (candidate == address) entry->second = true;
            }
        }
    }

    std::vector<std::pair<std::wstring, bool>> candidates;
    candidates.reserve(candidateHosts.size());
    for (const auto& [host, isThisComputer] : candidateHosts) {
        candidates.emplace_back(host, isThisComputer);
    }
    if (candidates.empty()) {
        error = L"No active Wi-Fi or Ethernet IPv4 subnet was available to scan.";
        return false;
    }

    std::atomic_size_t nextCandidate{0};
    std::mutex resultsMutex;
    std::vector<LocalOllamaService> found;
    const std::size_t workerCount = (std::min)(
        static_cast<std::size_t>(32U), candidates.size());
    std::vector<std::jthread> workers;
    workers.reserve(workerCount);

    for (std::size_t worker = 0; worker < workerCount; ++worker) {
        workers.emplace_back([&](std::stop_token workerStop) {
            while (!stopToken.stop_requested() &&
                   !workerStop.stop_requested()) {
                const std::size_t index =
                    nextCandidate.fetch_add(1U, std::memory_order_relaxed);
                if (index >= candidates.size()) break;

                LocalOllamaService service;
                if (probeLocalOllamaHost(
                        candidates[index].first, 650, service, candidates[index].second)) {
                    std::lock_guard<std::mutex> lock(resultsMutex);
                    found.push_back(std::move(service));
                }
            }
        });
    }

    for (auto& worker : workers) {
        if (worker.joinable()) worker.join();
    }
    if (stopToken.stop_requested()) {
        error = L"Local-network scan cancelled.";
        return false;
    }

    std::sort(found.begin(), found.end(),
        [](const LocalOllamaService& left, const LocalOllamaService& right) {
            return left.baseUrl < right.baseUrl;
        });
    services = std::move(found);
    return true;
}

bool discoverOpenAiCompatibleModels(
    const std::wstring& baseUrl,
    std::wstring_view apiKey,
    std::vector<std::wstring>& modelIds,
    std::wstring& error) {

    modelIds.clear();
    error.clear();
    ServiceDiscoveryEndpoint endpoint;
    if (!resolveServiceDiscoveryEndpoint(baseUrl, endpoint, error)) return false;

    std::string response;
    if (!requestJson(
            endpoint, L"GET", endpoint.modelsPath,
            apiKey, {}, response, error, 3000, endpoint.directConnection)) {
        return false;
    }
    return parseOpenAiCompatibleModelList(response, modelIds, error);
}

bool queryOllamaSpeechCapabilities(
    const std::wstring& baseUrl,
    std::wstring_view model,
    std::wstring_view apiKey,
    OllamaSpeechCapabilities& capabilities,
    std::wstring& error) {

    capabilities = OllamaSpeechCapabilities{};
    error.clear();
    if (model.empty()) {
        error = L"Choose a model before checking its speech capabilities.";
        return false;
    }

    ServiceDiscoveryEndpoint endpoint;
    if (!resolveServiceDiscoveryEndpoint(baseUrl, endpoint, error)) return false;

    std::string requestBody;
    if (!makeModelRequestJson(model, requestBody)) {
        error = L"The selected model name could not be encoded safely.";
        return false;
    }

    std::string response;
    if (!requestJson(
            endpoint, L"POST", endpoint.ollamaShowPath,
            apiKey, requestBody, response, error, 3000, endpoint.directConnection)) {
        return false;
    }
    return parseOllamaSpeechCapabilities(response, capabilities, error);
}

bool queryLlamaCppSpeechCapabilities(
    const std::wstring& baseUrl,
    std::wstring_view model,
    std::wstring_view apiKey,
    LlamaCppSpeechCapabilities& capabilities,
    std::wstring& error) {

    capabilities = LlamaCppSpeechCapabilities{};
    error.clear();
    if (model.empty()) {
        error = L"Choose a model before checking its llama.cpp speech capabilities.";
        return false;
    }

    ServiceDiscoveryEndpoint endpoint;
    if (!resolveServiceDiscoveryEndpoint(baseUrl, endpoint, error)) return false;

    std::wstring path = endpoint.llamaPropsPath;
    if (!model.empty()) {
        const std::wstring encodedModel = encodeQueryValue(model);
        if (encodedModel.empty()) {
            error = L"The selected model name could not be encoded safely for llama.cpp discovery.";
            return false;
        }
        path += L"?model=" + encodedModel;
    }

    std::string response;
    std::wstring propsError;
    DWORD propsStatus = 0U;
    const bool propsLoaded = requestJson(
        endpoint, L"GET", path,
        apiKey, {}, response, propsError, 3000,
        endpoint.directConnection, &propsStatus);
    if (!propsLoaded &&
        propsStatus != 404U &&
        propsStatus != 405U &&
        propsStatus != 501U) {
        error = std::move(propsError);
        return false;
    }
    if (propsLoaded &&
        !parseLlamaCppSpeechCapabilities(response, capabilities, error)) {
        return false;
    }

    // Older llama.cpp builds expose predefined voices through /props. Newer
    // model metadata can advertise audio output even without /props or a
    // named voice list; try /v1/models when /props is absent or inconclusive.
    if (propsLoaded &&
        capabilities.speechSupportKnown && capabilities.speechCapable) {
        return true;
    }

    std::string modelListResponse;
    std::wstring modelListError;
    if (!requestJson(
            endpoint, L"GET", endpoint.modelsPath,
            apiKey, {}, modelListResponse, modelListError,
            3000, endpoint.directConnection)) {
        error = propsLoaded
            ? std::move(modelListError)
            : propsError + L" The model-list fallback also failed. " + modelListError;
        return propsLoaded;
    }

    LlamaCppSpeechCapabilities modelCapabilities;
    if (!parseLlamaCppModelSpeechCapabilities(
            modelListResponse, model, modelCapabilities, modelListError)) {
        error = std::move(modelListError);
        return propsLoaded;
    }
    if (!propsLoaded) {
        capabilities.metadataAvailable = modelCapabilities.metadataAvailable;
    }
    if (modelCapabilities.speechSupportKnown) {
        capabilities.speechSupportKnown = true;
        capabilities.speechCapable = modelCapabilities.speechCapable;
    }
    return true;
}

} // namespace spokenloom::speech
