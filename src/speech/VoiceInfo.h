#pragma once

#include <string>

namespace spokenloom::speech {

enum class SpeechEngineKind {
    Sapi5,
    WindowsOneCore,
    OpenAiCompatible
};

struct SpeechVoiceInfo {
    SpeechEngineKind engine{SpeechEngineKind::Sapi5};
    std::wstring id;
    std::wstring displayName;
    std::wstring language;
    std::wstring vendor;
    std::wstring gender;
    std::wstring description;
};

} // namespace spokenloom::speech
