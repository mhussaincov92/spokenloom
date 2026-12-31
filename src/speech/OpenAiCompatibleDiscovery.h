#pragma once

#include <string>
#include <string_view>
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

[[nodiscard]] bool parseOllamaSpeechCapabilities(
    std::string_view utf8Json,
    OllamaSpeechCapabilities& capabilities,
    std::wstring& error);

} // namespace spokenloom::speech
