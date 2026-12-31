#pragma once

#include <cstddef>
#include <filesystem>
#include <functional>
#include <stop_token>
#include <string>
#include <string_view>

#include "EncoderSettings.h"
#include "ConversionMetrics.h"
#include "../speech/VoiceInfo.h"
#include "../speech/ISpeechProvider.h"

namespace spokenloom::audio {

[[nodiscard]] bool createSpeechProviderOpus(
    speech::ISpeechProvider& provider,
    std::wstring_view text,
    const std::filesystem::path& destination,
    const EncoderSettings& settings,
    int sapiRateAdjustment,
    std::stop_token stopToken,
    std::function<void(std::size_t completedCharacters, std::size_t totalCharacters)> progress,
    std::string& error,
    ConversionMetrics* metrics = nullptr);

[[nodiscard]] bool createSapi5Opus(
    const speech::SpeechVoiceInfo& voice,
    std::wstring_view text,
    const std::filesystem::path& destination,
    const EncoderSettings& settings,
    int sapiRateAdjustment,
    std::stop_token stopToken,
    std::function<void(std::size_t completedCharacters, std::size_t totalCharacters)> progress,
    std::string& error,
    ConversionMetrics* metrics = nullptr);

} // namespace spokenloom::audio
