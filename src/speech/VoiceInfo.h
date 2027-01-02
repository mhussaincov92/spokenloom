#pragma once

#include <string>

#include <winrt/Windows.Media.SpeechSynthesis.h>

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

    // WinRT marks VoiceInformation as agile, so this installed voice object
    // can be used by the synthesis worker without re-enumerating AllVoices.
    winrt::Windows::Media::SpeechSynthesis::VoiceInformation nativeOneCoreVoice{nullptr};
};

} // namespace spokenloom::speech
