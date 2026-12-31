#pragma once

#include <string>

namespace spokenloom::app {

// Speech API credentials are kept in the current Windows user's Credential
// Manager. They are deliberately not stored beside ordinary preferences.
[[nodiscard]] bool saveSpeechApiKey(
    const std::wstring& baseUrl,
    std::wstring apiKey,
    std::wstring& error);

[[nodiscard]] bool loadSpeechApiKey(
    const std::wstring& baseUrl,
    std::wstring& apiKey,
    std::wstring& error);

[[nodiscard]] bool deleteSpeechApiKey(
    const std::wstring& baseUrl,
    std::wstring& error);

} // namespace spokenloom::app
