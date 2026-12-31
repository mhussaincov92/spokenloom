#pragma once

#include <filesystem>
#include <stop_token>
#include <string>
#include <string_view>

#include "EncoderSettings.h"
#include "../speech/VoiceInfo.h"

namespace spokenloom::audio {

[[nodiscard]] bool createSapi5Mp3(
    const speech::SpeechVoiceInfo& voice,
    std::wstring_view text,
    const std::filesystem::path& destination,
    const EncoderSettings& settings,
    std::stop_token stopToken,
    std::string& error);

} // namespace spokenloom::audio
