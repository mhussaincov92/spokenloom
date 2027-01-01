#pragma once

#include "ISpeechProvider.h"
#include "VoiceInfo.h"

namespace spokenloom::speech {

class WindowsOneCoreSpeechProvider final : public ISpeechProvider {
public:
    explicit WindowsOneCoreSpeechProvider(SpeechVoiceInfo voice);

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
