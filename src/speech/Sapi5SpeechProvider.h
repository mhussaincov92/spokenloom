#pragma once

#include <string>

#include "ISpeechProvider.h"
#include "VoiceInfo.h"

namespace spokenloom::speech {

class Sapi5SpeechProvider final : public ISpeechProvider {
public:
    explicit Sapi5SpeechProvider(SpeechVoiceInfo voice);

    [[nodiscard]] const SpeechProviderInfo& info() const noexcept override;

    bool generate(
        std::wstring_view text,
        const SpeechRequest& request,
        IAudioStreamSink& sink,
        std::stop_token stopToken,
        std::string& error) override;

private:
    SpeechVoiceInfo voice_;
    SpeechProviderInfo providerInfo_;
};

} // namespace spokenloom::speech
