#pragma once

#include <string>

#include "ISpeechProvider.h"
#include "OpenAiCompatibleSpeechSettings.h"

namespace spokenloom::speech {

class OpenAiCompatibleSpeechProvider final : public ISpeechProvider {
public:
    OpenAiCompatibleSpeechProvider(
        OpenAiCompatibleSpeechSettings settings,
        std::wstring apiKey);
    ~OpenAiCompatibleSpeechProvider() override;

    OpenAiCompatibleSpeechProvider(
        const OpenAiCompatibleSpeechProvider&) = delete;
    OpenAiCompatibleSpeechProvider& operator=(
        const OpenAiCompatibleSpeechProvider&) = delete;

    [[nodiscard]] const SpeechProviderInfo& info() const noexcept override;

    bool generate(
        std::wstring_view text,
        const SpeechRequest& request,
        IAudioStreamSink& sink,
        std::stop_token stopToken,
        std::string& error) override;

private:
    OpenAiCompatibleSpeechSettings settings_;
    std::wstring apiKey_;
    SpeechProviderInfo providerInfo_;
};

} // namespace spokenloom::speech
