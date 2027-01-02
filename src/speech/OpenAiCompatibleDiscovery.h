#pragma once

#include <string>
#include <string_view>
#include <stop_token>
#include <vector>

namespace spokenloom::speech {

// Model identifiers returned by the OpenAI-compatible GET /v1/models route.
// A model listing is not proof that a model can generate speech.
[[nodiscard]] bool parseOpenAiCompatibleModelList(
    std::string_view utf8Json,
    std::vector<std::wstring>& modelIds,
    std::wstring& error);

// Ollama-specific metadata returned by POST /api/show. These fields must not
// be assumed to exist on arbitrary OpenAI-compatible servers.
struct LocalOllamaService {
    std::wstring baseUrl;
    std::vector<std::wstring> installedModels;
    bool isThisComputer{false};
};

struct OllamaSpeechCapabilities {
    bool metadataAvailable{false};
    bool speechSupportKnown{false};
    bool speechCapable{false};
    bool supportsWav{false};
    bool supportsPcm{false};
    bool supportsAdjustableSpeed{false};
    double fixedSpeed{1.0};
    std::vector<std::wstring> voices;
};

// llama.cpp exposes predefined TTS voices through GET /props and may report
// audio output in GET /v1/models architecture metadata. A model name alone
// is never treated as proof of speech capability; the voice list may be empty
// when the server should choose the model's default voice.
struct LlamaCppSpeechCapabilities {
    bool metadataAvailable{false};
    bool speechSupportKnown{false};
    bool speechCapable{false};
    std::vector<std::wstring> voices;
};

[[nodiscard]] bool parseOllamaInstalledModels(
    std::string_view utf8Json,
    std::vector<std::wstring>& modelIds,
    std::wstring& error);

// Quick, direct check of the Ollama listener on this PC (127.0.0.1:11434).
// No proxy or external network is used.
[[nodiscard]] bool detectLocalOllama(
    LocalOllamaService& service,
    bool& found,
    std::wstring& error);

// Scan only the active Wi-Fi/Ethernet adapter's current IPv4 /24 segment,
// checking the Ollama port 11434. Never scans public addresses.
[[nodiscard]] bool scanLocalNetworkForOllama(
    std::vector<LocalOllamaService>& services,
    std::stop_token stopToken,
    std::wstring& error);

[[nodiscard]] bool parseOllamaSpeechCapabilities(
    std::string_view utf8Json,
    OllamaSpeechCapabilities& capabilities,
    std::wstring& error);

[[nodiscard]] bool parseLlamaCppSpeechCapabilities(
    std::string_view utf8Json,
    LlamaCppSpeechCapabilities& capabilities,
    std::wstring& error);

// Read the selected model's advertised output modalities from llama.cpp's
// OpenAI-compatible GET /v1/models metadata. An explicit "audio" output
// confirms TTS even when the model does not publish predefined voices.
[[nodiscard]] bool parseLlamaCppModelSpeechCapabilities(
    std::string_view utf8Json,
    std::wstring_view modelId,
    LlamaCppSpeechCapabilities& capabilities,
    std::wstring& error);


// Fetch GET /v1/models from a configured OpenAI-compatible base URL.
// The base URL must use HTTPS unless it is a loopback or private LAN/VPN address.
[[nodiscard]] bool discoverOpenAiCompatibleModels(
    const std::wstring& baseUrl,
    std::wstring_view apiKey,
    std::vector<std::wstring>& modelIds,
    std::wstring& error);

// Fetch Ollama POST /api/show metadata for one model. Non-Ollama services
// may not expose this route; callers should preserve the capability-unknown state.
[[nodiscard]] bool queryOllamaSpeechCapabilities(
    const std::wstring& baseUrl,
    std::wstring_view model,
    std::wstring_view apiKey,
    OllamaSpeechCapabilities& capabilities,
    std::wstring& error);

// Query llama.cpp's model-aware GET /props endpoint. The model is passed as
// a URL-encoded query parameter for router-mode servers.
[[nodiscard]] bool queryLlamaCppSpeechCapabilities(
    const std::wstring& baseUrl,
    std::wstring_view model,
    std::wstring_view apiKey,
    LlamaCppSpeechCapabilities& capabilities,
    std::wstring& error);

} // namespace spokenloom::speech
