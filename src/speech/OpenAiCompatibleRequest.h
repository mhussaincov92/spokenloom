#pragma once

#include <string>
#include <string_view>

#include "OpenAiCompatibleSpeechSettings.h"

namespace spokenloom::speech {

enum class OpenAiCompatibleNetworkScope {
    Loopback,
    PrivateNetwork,
    PublicNetwork,
    UnclassifiedHost
};

[[nodiscard]] OpenAiCompatibleNetworkScope classifyOpenAiCompatibleHost(
    std::wstring_view host) noexcept;
[[nodiscard]] OpenAiCompatibleNetworkScope classifyOpenAiCompatibleBaseUrl(
    const std::wstring& baseUrl) noexcept;
[[nodiscard]] bool isLocalOpenAiCompatibleScope(
    OpenAiCompatibleNetworkScope scope) noexcept;

// Public and unclassified endpoints must use an API key. Loopback and
// private LAN/VPN services may be used without one, subject to user consent.
[[nodiscard]] bool requiresOpenAiCompatibleApiKey(
    OpenAiCompatibleNetworkScope scope) noexcept;

struct OpenAiCompatibleEndpoint {
    std::wstring host;
    std::wstring path;
    unsigned short port{0};
    unsigned long requestFlags{0};
    bool directConnection{false};
};

// Accept HTTPS endpoints, or plain HTTP for loopback/private-network hosts.
// A base URL such as https://api.openai.com/v1 becomes /v1/audio/speech.
[[nodiscard]] bool resolveOpenAiCompatibleEndpoint(
    const std::wstring& baseUrl,
    OpenAiCompatibleEndpoint& endpoint,
    std::wstring& error);

// Build the standard OpenAI-compatible speech request. Audio is requested as
// WAV so the caller can decode/resample it to Spokenloom's selected output.
[[nodiscard]] bool buildOpenAiCompatibleSpeechRequest(
    const OpenAiCompatibleSpeechSettings& settings,
    std::wstring_view text,
    std::string& jsonBody,
    std::wstring& error);

} // namespace spokenloom::speech
