#pragma once

#include <string>
#include <vector>

#include "VoiceInfo.h"

namespace spokenloom::speech {

[[nodiscard]] std::vector<SpeechVoiceInfo> enumerateSapi5Voices(
    std::wstring& error);

[[nodiscard]] std::vector<SpeechVoiceInfo> enumerateOneCoreVoices(
    std::wstring& error);

} // namespace spokenloom::speech
