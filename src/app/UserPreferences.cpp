#include "UserPreferences.h"

#include <windows.h>

#include <string>
#include <cmath>

namespace spokenloom::app {
namespace {

constexpr wchar_t kRegistryKeyPath[] = L"Software\\Spokenloom";
constexpr DWORD kMaximumStringBytes = 128U * 1024U;

const wchar_t* effectiveKeyPath(const wchar_t* requestedPath) {
    return requestedPath != nullptr && requestedPath[0] != L'\0'
        ? requestedPath
        : kRegistryKeyPath;
}

DWORD readDword(HKEY key, const wchar_t* name, DWORD fallback) {
    DWORD type = 0;
    DWORD value = fallback;
    DWORD byteCount = sizeof(value);
    if (RegQueryValueExW(
            key,
            name,
            nullptr,
            &type,
            reinterpret_cast<BYTE*>(&value),
            &byteCount) != ERROR_SUCCESS ||
        type != REG_DWORD ||
        byteCount != sizeof(value)) {
        return fallback;
    }
    return value;
}

std::wstring readString(HKEY key, const wchar_t* name) {
    DWORD type = 0;
    DWORD byteCount = 0;
    if (RegQueryValueExW(
            key, name, nullptr, &type, nullptr, &byteCount) != ERROR_SUCCESS ||
        type != REG_SZ ||
        byteCount < sizeof(wchar_t) ||
        byteCount > kMaximumStringBytes ||
        byteCount % sizeof(wchar_t) != 0) {
        return {};
    }

    std::wstring value(byteCount / sizeof(wchar_t), L'\0');
    if (RegQueryValueExW(
            key,
            name,
            nullptr,
            &type,
            reinterpret_cast<BYTE*>(value.data()),
            &byteCount) != ERROR_SUCCESS ||
        type != REG_SZ ||
        value.empty() ||
        value.back() != L'\0') {
        return {};
    }

    value.pop_back();
    const std::size_t embeddedNull = value.find(L'\0');
    if (embeddedNull != std::wstring::npos) {
        value.resize(embeddedNull);
    }
    return value;
}

bool writeDword(HKEY key, const wchar_t* name, DWORD value) {
    return RegSetValueExW(
        key,
        name,
        0,
        REG_DWORD,
        reinterpret_cast<const BYTE*>(&value),
        sizeof(value)) == ERROR_SUCCESS;
}

bool writeString(HKEY key, const wchar_t* name, const std::wstring& value) {
    if (value.size() >= kMaximumStringBytes / sizeof(wchar_t)) {
        return false;
    }

    const DWORD byteCount = static_cast<DWORD>(
        (value.size() + 1U) * sizeof(wchar_t));
    return RegSetValueExW(
        key,
        name,
        0,
        REG_SZ,
        reinterpret_cast<const BYTE*>(value.c_str()),
        byteCount) == ERROR_SUCCESS;
}

bool isSupportedSampleRate(
    audio::OutputContainer container,
    DWORD sampleRate) {
    if (container == audio::OutputContainer::OggOpus) {
        return sampleRate == 8'000 || sampleRate == 12'000 ||
            sampleRate == 16'000 || sampleRate == 24'000 ||
            sampleRate == 48'000;
    }
    return sampleRate == 32'000 || sampleRate == 44'100 ||
        sampleRate == 48'000;
}

bool isSupportedBitrate(
    audio::OutputContainer container,
    DWORD bitrate) {
    if (container == audio::OutputContainer::OggOpus) {
        return bitrate >= 500U && bitrate <= 512'000U;
    }
    return bitrate >= 32'000U && bitrate <= 320'000U;
}

} // namespace

bool loadUserPreferences(
    UserPreferences& preferences,
    std::wstring& error,
    const wchar_t* registryKeyPath) {

    error.clear();
    preferences = UserPreferences{};

    HKEY key = nullptr;
    const LSTATUS openResult = RegOpenKeyExW(
        HKEY_CURRENT_USER,
        effectiveKeyPath(registryKeyPath),
        0,
        KEY_QUERY_VALUE,
        &key);
    if (openResult == ERROR_FILE_NOT_FOUND ||
        openResult == ERROR_PATH_NOT_FOUND) {
        return true;
    }
    if (openResult != ERROR_SUCCESS) {
        error = L"Windows could not read Spokenloom preferences from the current user's registry.";
        return false;
    }

    const DWORD containerValue = readDword(
        key, L"OutputContainer",
        static_cast<DWORD>(audio::OutputContainer::Mp3));
    if (containerValue <= static_cast<DWORD>(audio::OutputContainer::OggOpus)) {
        preferences.encoderSettings.outputContainer =
            static_cast<audio::OutputContainer>(containerValue);
    }

    const DWORD channelValue = readDword(
        key, L"OutputChannels",
        static_cast<DWORD>(audio::ChannelLayout::Mono));
    if (channelValue == static_cast<DWORD>(audio::ChannelLayout::Mono) ||
        channelValue == static_cast<DWORD>(audio::ChannelLayout::Stereo)) {
        preferences.encoderSettings.outputChannels =
            static_cast<audio::ChannelLayout>(channelValue);
    }

    const DWORD sampleRate = readDword(
        key, L"OutputSampleRateHz",
        preferences.encoderSettings.outputSampleRateHz);
    if (isSupportedSampleRate(
            preferences.encoderSettings.outputContainer,
            sampleRate)) {
        preferences.encoderSettings.outputSampleRateHz = sampleRate;
    }

    const DWORD bitrate = readDword(
        key, L"TargetBitrateBps",
        preferences.encoderSettings.targetBitrateBps);
    if (isSupportedBitrate(
            preferences.encoderSettings.outputContainer,
            bitrate)) {
        preferences.encoderSettings.targetBitrateBps = bitrate;
    }

    const DWORD showEditor = readDword(
        key, L"ShowTextEditor",
        preferences.showTextEditor ? 1U : 0U);
    if (showEditor <= 1U) {
        preferences.showTextEditor = showEditor == 1U;
    }

    // Store -10..+10 as a non-negative 0..20 value.
    const DWORD savedRate = readDword(key, L"SapiRateAdjustment", 10U);
    if (savedRate <= 20U) {
        preferences.sapiRateAdjustment = static_cast<int>(savedRate) - 10;
    }

    preferences.defaultOutputDirectory =
        readString(key, L"DefaultOutputDirectory");

    const DWORD voiceEngine = readDword(
        key, L"PreferredVoiceEngine",
        static_cast<DWORD>(speech::SpeechEngineKind::Sapi5));
    if (voiceEngine <= static_cast<DWORD>(speech::SpeechEngineKind::OpenAiCompatible)) {
        preferences.preferredVoiceEngine =
            static_cast<speech::SpeechEngineKind>(voiceEngine);
    }
    preferences.preferredVoiceId = readString(key, L"PreferredVoiceId");

    auto& openAiSpeech = preferences.openAiCompatibleSpeech;
    openAiSpeech.enabled =
        readDword(key, L"OpenAiSpeechEnabled", 0U) == 1U;
    openAiSpeech.baseUrl = readString(key, L"OpenAiSpeechBaseUrl");
    openAiSpeech.model = readString(key, L"OpenAiSpeechModel");
    openAiSpeech.voice = readString(key, L"OpenAiSpeechVoice");
    openAiSpeech.instructions = readString(key, L"OpenAiSpeechInstructions");
    openAiSpeech.sendSpeed =
        readDword(key, L"OpenAiSpeechSendSpeed", 0U) == 1U;
    const DWORD speedMilli =
        readDword(key, L"OpenAiSpeechSpeedMilli", 1000U);
    if (speedMilli >= 250U && speedMilli <= 4000U) {
        openAiSpeech.speed = static_cast<double>(speedMilli) / 1000.0;
    }

    RegCloseKey(key);
    return true;
}

bool saveUserPreferences(
    const UserPreferences& preferences,
    std::wstring& error,
    const wchar_t* registryKeyPath) {

    error.clear();

    HKEY key = nullptr;
    const LSTATUS createResult = RegCreateKeyExW(
        HKEY_CURRENT_USER,
        effectiveKeyPath(registryKeyPath),
        0,
        nullptr,
        REG_OPTION_NON_VOLATILE,
        KEY_SET_VALUE,
        nullptr,
        &key,
        nullptr);
    if (createResult != ERROR_SUCCESS) {
        error = L"Windows could not create the Spokenloom preferences registry key.";
        return false;
    }

    const bool saved =
        writeDword(
            key,
            L"OutputContainer",
            static_cast<DWORD>(preferences.encoderSettings.outputContainer)) &&
        writeDword(
            key,
            L"OutputChannels",
            static_cast<DWORD>(preferences.encoderSettings.outputChannels)) &&
        writeDword(
            key,
            L"OutputSampleRateHz",
            preferences.encoderSettings.outputSampleRateHz) &&
        writeDword(
            key,
            L"TargetBitrateBps",
            preferences.encoderSettings.targetBitrateBps) &&
        writeDword(
            key,
            L"ShowTextEditor",
            preferences.showTextEditor ? 1U : 0U) &&
        writeDword(
            key,
            L"SapiRateAdjustment",
            static_cast<DWORD>(
                spokenloom::speech::clampSapiRateAdjustment(
                    preferences.sapiRateAdjustment) + 10)) &&
        writeString(
            key,
            L"DefaultOutputDirectory",
            preferences.defaultOutputDirectory) &&
        writeDword(
            key,
            L"PreferredVoiceEngine",
            static_cast<DWORD>(preferences.preferredVoiceEngine)) &&
        writeString(
            key,
            L"PreferredVoiceId",
            preferences.preferredVoiceId) &&
        writeDword(
            key,
            L"OpenAiSpeechEnabled",
            preferences.openAiCompatibleSpeech.enabled ? 1U : 0U) &&
        writeString(
            key,
            L"OpenAiSpeechBaseUrl",
            preferences.openAiCompatibleSpeech.baseUrl) &&
        writeString(
            key,
            L"OpenAiSpeechModel",
            preferences.openAiCompatibleSpeech.model) &&
        writeString(
            key,
            L"OpenAiSpeechVoice",
            preferences.openAiCompatibleSpeech.voice) &&
        writeString(
            key,
            L"OpenAiSpeechInstructions",
            preferences.openAiCompatibleSpeech.instructions) &&
        writeDword(
            key,
            L"OpenAiSpeechSendSpeed",
            preferences.openAiCompatibleSpeech.sendSpeed ? 1U : 0U) &&
        writeDword(
            key,
            L"OpenAiSpeechSpeedMilli",
            static_cast<DWORD>(
                std::lround(
                    std::isfinite(preferences.openAiCompatibleSpeech.speed) &&
                    preferences.openAiCompatibleSpeech.speed >= 0.25 &&
                    preferences.openAiCompatibleSpeech.speed <= 4.0
                        ? preferences.openAiCompatibleSpeech.speed * 1000.0
                        : 1000.0)));

    RegCloseKey(key);

    if (!saved) {
        error = L"Windows could not save all Spokenloom preferences to the current user's registry.";
        return false;
    }
    return true;
}

} // namespace spokenloom::app
