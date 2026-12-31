#include <windows.h>

#include <iostream>
#include <string>

#include "app/SpeechCredentialStore.h"

namespace {

bool check(bool passed, const wchar_t* message) {
    if (!passed) {
        std::wcerr << L"FAIL: " << message << L"\n";
        return false;
    }
    std::wcout << L"PASS: " << message << L"\n";
    return true;
}

} // namespace

int wmain() {
    const std::wstring testUrl =
        L"https://speech-credential-probe.invalid/v1";
    const std::wstring testKey =
        L"spokenloom-ci-only-test-key-do-not-use";

    bool passed = true;
    std::wstring error;
    std::wstring loaded;

    passed = check(
        spokenloom::app::deleteSpeechApiKey(testUrl, error),
        L"The test starts without a stored speech API credential.") && passed;

    passed = check(
        spokenloom::app::saveSpeechApiKey(testUrl, testKey, error),
        L"A speech API key can be saved to Windows Credential Manager.") && passed;

    passed = check(
        spokenloom::app::loadSpeechApiKey(testUrl, loaded, error) &&
            loaded == testKey,
        L"A speech API key can be read back for the same configured endpoint.") && passed;

    passed = check(
        spokenloom::app::loadSpeechApiKey(
            L"https://different-endpoint.invalid/v1",
            loaded,
            error) && loaded.empty(),
        L"Credentials are not reused for a different endpoint.") && passed;

    passed = check(
        spokenloom::app::deleteSpeechApiKey(testUrl, error),
        L"The test API key can be deleted from Credential Manager.") && passed;

    loaded.assign(L"leftover");
    passed = check(
        spokenloom::app::loadSpeechApiKey(testUrl, loaded, error) &&
            loaded.empty(),
        L"A deleted API key is no longer returned.") && passed;

    if (!passed) {
        (void)spokenloom::app::deleteSpeechApiKey(testUrl, error);
        return 1;
    }

    std::wcout << L"PASS: speech credential store runtime tests succeeded.\n";
    return 0;
}
