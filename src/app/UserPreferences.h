#pragma once

#include <string>

#include "../audio/EncoderSettings.h"
#include "../speech/VoiceInfo.h"
#include "../speech/SapiRateAdjustment.h"
#include "../speech/OpenAiCompatibleSpeechSettings.h"

namespace spokenloom::app {

struct UserPreferences {
    audio::EncoderSettings encoderSettings{};
    bool showTextEditor{true};
    int sapiRateAdjustment{speech::kDefaultSapiRateAdjustment};
    std::wstring defaultOutputDirectory;
    speech::SpeechEngineKind preferredVoiceEngine{
        speech::SpeechEngineKind::Sapi5};
    std::wstring preferredVoiceId;
    speech::OpenAiCompatibleSpeechSettings openAiCompatibleSpeech;
};

// Preferences are stored per Windows user in the registry. Passing a
// different key path is supported for isolated runtime tests.
[[nodiscard]] bool loadUserPreferences(
    UserPreferences& preferences,
    std::wstring& error,
    const wchar_t* registryKeyPath = nullptr);

[[nodiscard]] bool saveUserPreferences(
    const UserPreferences& preferences,
    std::wstring& error,
    const wchar_t* registryKeyPath = nullptr);

} // namespace spokenloom::app
