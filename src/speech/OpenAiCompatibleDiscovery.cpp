#include "OpenAiCompatibleDiscovery.h"

#include <windows.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/base.h>

#include <algorithm>
#include <limits>
#include <string>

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

} // namespace spokenloom::speech
