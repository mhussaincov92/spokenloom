#include <windows.h>

#include <iostream>
#include <string>

#include "app/UserPreferences.h"

namespace {

constexpr wchar_t kTestKey[] =
    L"Software\\Spokenloom\\PreferencesRuntimeProbe";

bool check(bool condition, const wchar_t* description) {
    if (!condition) {
        std::wcerr << L"FAIL: " << description << L"\n";
        return false;
    }
    std::wcout << L"PASS: " << description << L"\n";
    return true;
}

bool writeTestDword(HKEY key, const wchar_t* name, DWORD value) {
    return RegSetValueExW(
        key,
        name,
        0,
        REG_DWORD,
        reinterpret_cast<const BYTE*>(&value),
        sizeof(value)) == ERROR_SUCCESS;
}

void removeTestKey() {
    RegDeleteTreeW(HKEY_CURRENT_USER, kTestKey);
}

} // namespace

int wmain() {
    removeTestKey();

    spokenloom::app::UserPreferences defaults;
    std::wstring error;
    bool passed = spokenloom::app::loadUserPreferences(
        defaults, error, kTestKey);
    passed = check(
        passed &&
            defaults.encoderSettings.outputContainer ==
                spokenloom::audio::OutputContainer::Mp3 &&
            defaults.encoderSettings.outputChannels ==
                spokenloom::audio::ChannelLayout::Mono &&
            defaults.encoderSettings.outputSampleRateHz == 48'000U &&
            defaults.encoderSettings.targetBitrateBps == 128'000U &&
            defaults.showTextEditor &&
            defaults.sapiRateAdjustment == 0 &&
            defaults.defaultOutputDirectory.empty() &&
            defaults.preferredVoiceId.empty() &&
            !defaults.openAiCompatibleSpeech.enabled &&
            defaults.openAiCompatibleSpeech.baseUrl.empty() &&
            defaults.openAiCompatibleSpeech.model.empty() &&
            defaults.openAiCompatibleSpeech.voice.empty() &&
            defaults.openAiCompatibleSpeech.speed == 1.0,
        L"A missing preferences key uses safe application defaults.") && passed;

    spokenloom::app::UserPreferences expected;
    expected.encoderSettings.outputContainer =
        spokenloom::audio::OutputContainer::OggOpus;
    expected.encoderSettings.outputChannels =
        spokenloom::audio::ChannelLayout::Stereo;
    expected.encoderSettings.outputSampleRateHz = 24'000U;
    expected.encoderSettings.targetBitrateBps = 321'000U;
    expected.showTextEditor = false;
    expected.sapiRateAdjustment = -7;
    expected.defaultOutputDirectory =
        L"C:\\Spokenloom Probe\\Audiobooks";
    expected.preferredVoiceEngine =
        spokenloom::speech::SpeechEngineKind::WindowsOneCore;
    expected.preferredVoiceId =
        L"Probe\\WindowsOneCore\\VoiceToken";
    expected.openAiCompatibleSpeech.enabled = true;
    expected.openAiCompatibleSpeech.baseUrl = L"http://127.0.0.1:8880/v1";
    expected.openAiCompatibleSpeech.model = L"kokoro";
    expected.openAiCompatibleSpeech.voice = L"bf_george";
    expected.openAiCompatibleSpeech.instructions = L"Read British English clearly.";
    expected.openAiCompatibleSpeech.sendSpeed = true;
    expected.openAiCompatibleSpeech.speed = 0.85;

    const bool saveSucceeded = spokenloom::app::saveUserPreferences(
        expected, error, kTestKey);
    passed = check(
        saveSucceeded,
        L"All preferences can be written to an isolated registry key.") && passed;

    spokenloom::app::UserPreferences actual;
    const bool loadSucceeded = spokenloom::app::loadUserPreferences(
        actual, error, kTestKey);
    passed = check(
        loadSucceeded &&
            actual.encoderSettings.outputContainer ==
                expected.encoderSettings.outputContainer &&
            actual.encoderSettings.outputChannels ==
                expected.encoderSettings.outputChannels &&
            actual.encoderSettings.outputSampleRateHz ==
                expected.encoderSettings.outputSampleRateHz &&
            actual.encoderSettings.targetBitrateBps ==
                expected.encoderSettings.targetBitrateBps &&
            actual.showTextEditor == expected.showTextEditor &&
            actual.sapiRateAdjustment == expected.sapiRateAdjustment &&
            actual.defaultOutputDirectory ==
                expected.defaultOutputDirectory &&
            actual.preferredVoiceEngine == expected.preferredVoiceEngine &&
            actual.preferredVoiceId == expected.preferredVoiceId &&
            actual.openAiCompatibleSpeech.enabled ==
                expected.openAiCompatibleSpeech.enabled &&
            actual.openAiCompatibleSpeech.baseUrl ==
                expected.openAiCompatibleSpeech.baseUrl &&
            actual.openAiCompatibleSpeech.model ==
                expected.openAiCompatibleSpeech.model &&
            actual.openAiCompatibleSpeech.voice ==
                expected.openAiCompatibleSpeech.voice &&
            actual.openAiCompatibleSpeech.instructions ==
                expected.openAiCompatibleSpeech.instructions &&
            actual.openAiCompatibleSpeech.sendSpeed ==
                expected.openAiCompatibleSpeech.sendSpeed &&
            std::abs(actual.openAiCompatibleSpeech.speed -
                expected.openAiCompatibleSpeech.speed) < 0.001,
        L"Output format, channels, rate, bitrate, editor toggle, folder and voice ID survive a restart round-trip.") && passed;

    HKEY key = nullptr;
    if (RegOpenKeyExW(
            HKEY_CURRENT_USER,
            kTestKey,
            0,
            KEY_SET_VALUE,
            &key) == ERROR_SUCCESS) {
        const bool corruptedValuesWritten =
            writeTestDword(key, L"OutputContainer", 99U) &&
            writeTestDword(key, L"OutputChannels", 99U) &&
            writeTestDword(key, L"OutputSampleRateHz", 123U) &&
            writeTestDword(key, L"TargetBitrateBps", 0U) &&
            writeTestDword(key, L"ShowTextEditor", 7U) &&
            writeTestDword(key, L"SapiRateAdjustment", 99U) &&
            writeTestDword(key, L"OpenAiSpeechEnabled", 7U) &&
            writeTestDword(key, L"OpenAiSpeechSpeedMilli", 9999U);
        RegCloseKey(key);

        spokenloom::app::UserPreferences recovered;
        const bool recoveredLoad = spokenloom::app::loadUserPreferences(
            recovered, error, kTestKey);
        passed = check(
            corruptedValuesWritten &&
                recoveredLoad &&
                recovered.encoderSettings.outputContainer ==
                    spokenloom::audio::OutputContainer::Mp3 &&
                recovered.encoderSettings.outputChannels ==
                    spokenloom::audio::ChannelLayout::Mono &&
                recovered.encoderSettings.outputSampleRateHz == 48'000U &&
                recovered.encoderSettings.targetBitrateBps == 128'000U &&
                recovered.showTextEditor &&
                recovered.sapiRateAdjustment == 0 &&
                !recovered.openAiCompatibleSpeech.enabled &&
                recovered.openAiCompatibleSpeech.speed == 1.0,
            L"Invalid or out-of-range registry values safely fall back to defaults.") && passed;
    } else {
        passed = check(
            false,
            L"The runtime test could reopen its isolated registry key.") && passed;
    }

    removeTestKey();
    if (!passed) {
        return 1;
    }

    std::wcout << L"PASS: Spokenloom preferences runtime tests succeeded.\n";
    return 0;
}
