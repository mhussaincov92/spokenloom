#include "SpeechCredentialStore.h"

#include <windows.h>
#include <wincred.h>

#include <algorithm>
#include <limits>
#include <string>
#include <vector>

#include "../speech/OpenAiCompatibleRequest.h"

namespace spokenloom::app {
namespace {

constexpr std::size_t kMaximumApiKeyCharacters = 4096U;

std::wstring credentialTargetName(
    const std::wstring& baseUrl,
    std::wstring& error) {

    spokenloom::speech::OpenAiCompatibleEndpoint endpoint;
    if (!spokenloom::speech::resolveOpenAiCompatibleEndpoint(
            baseUrl,
            endpoint,
            error)) {
        return {};
    }

    std::wstring host = endpoint.host;
    std::transform(host.begin(), host.end(), host.begin(),
        [](wchar_t character) {
            return static_cast<wchar_t>(towlower(character));
        });

    const std::wstring scheme =
        endpoint.requestFlags != 0U ? L"https://" : L"http://";
    return L"Spokenloom.SpeechApi|" +
        scheme + host + L":" + std::to_wstring(endpoint.port) +
        endpoint.path;
}

bool isValidApiKey(const std::wstring& apiKey) {
    if (apiKey.empty() || apiKey.size() > kMaximumApiKeyCharacters) {
        return false;
    }
    return std::all_of(apiKey.begin(), apiKey.end(), [](wchar_t character) {
        return character >= 0x21 && character <= 0x7E;
    });
}

void wipe(std::wstring& value) noexcept {
    if (!value.empty()) {
        SecureZeroMemory(
            value.data(),
            value.size() * sizeof(wchar_t));
        value.clear();
    }
}

} // namespace

bool saveSpeechApiKey(
    const std::wstring& baseUrl,
    std::wstring apiKey,
    std::wstring& error) {

    error.clear();
    const std::wstring target = credentialTargetName(baseUrl, error);
    if (target.empty()) {
        wipe(apiKey);
        return false;
    }

    if (!isValidApiKey(apiKey)) {
        wipe(apiKey);
        error =
            L"The API key must contain between 1 and 4096 printable ASCII characters.";
        return false;
    }

    const std::size_t byteCount = apiKey.size() * sizeof(wchar_t);
    if (byteCount > static_cast<std::size_t>((std::numeric_limits<DWORD>::max)())) {
        wipe(apiKey);
        error = L"The API key is too large for Windows Credential Manager.";
        return false;
    }

    CREDENTIALW credential{};
    credential.Type = CRED_TYPE_GENERIC;
    credential.TargetName = const_cast<LPWSTR>(target.c_str());
    credential.Comment = const_cast<LPWSTR>(
        L"Spokenloom OpenAI-compatible speech API key");
    credential.CredentialBlobSize = static_cast<DWORD>(byteCount);
    credential.CredentialBlob = reinterpret_cast<LPBYTE>(apiKey.data());
    credential.Persist = CRED_PERSIST_LOCAL_MACHINE;
    credential.UserName = const_cast<LPWSTR>(L"Speech API key");

    const BOOL saved = CredWriteW(&credential, 0);
    const DWORD savedError = saved ? ERROR_SUCCESS : GetLastError();
    wipe(apiKey);

    if (!saved) {
        error = L"Windows Credential Manager could not save the speech API key. "
            L"Windows error " + std::to_wstring(savedError) + L".";
        return false;
    }
    return true;
}

bool loadSpeechApiKey(
    const std::wstring& baseUrl,
    std::wstring& apiKey,
    std::wstring& error) {

    error.clear();
    wipe(apiKey);

    const std::wstring target = credentialTargetName(baseUrl, error);
    if (target.empty()) {
        return false;
    }

    PCREDENTIALW credential = nullptr;
    if (!CredReadW(
            target.c_str(),
            CRED_TYPE_GENERIC,
            0,
            &credential)) {
        const DWORD readError = GetLastError();
        if (readError == ERROR_NOT_FOUND) {
            return true;
        }
        error = L"Windows Credential Manager could not read the speech API key. "
            L"Windows error " + std::to_wstring(readError) + L".";
        return false;
    }

    bool valid = credential->CredentialBlob != nullptr &&
        credential->CredentialBlobSize >= sizeof(wchar_t) &&
        credential->CredentialBlobSize % sizeof(wchar_t) == 0U &&
        credential->CredentialBlobSize <=
            kMaximumApiKeyCharacters * sizeof(wchar_t);

    if (valid) {
        const auto* characters =
            reinterpret_cast<const wchar_t*>(credential->CredentialBlob);
        const std::size_t count =
            credential->CredentialBlobSize / sizeof(wchar_t);
        apiKey.assign(characters, count);
        valid = apiKey.find(L'\0') == std::wstring::npos &&
            isValidApiKey(apiKey);
    }

    if (credential->CredentialBlob != nullptr) {
        SecureZeroMemory(
            credential->CredentialBlob,
            credential->CredentialBlobSize);
    }
    CredFree(credential);

    if (!valid) {
        wipe(apiKey);
        error = L"The saved speech API key is damaged or has an unsupported format.";
        return false;
    }
    return true;
}

bool deleteSpeechApiKey(
    const std::wstring& baseUrl,
    std::wstring& error) {

    error.clear();
    const std::wstring target = credentialTargetName(baseUrl, error);
    if (target.empty()) {
        return false;
    }

    if (CredDeleteW(target.c_str(), CRED_TYPE_GENERIC, 0)) {
        return true;
    }

    const DWORD deleteError = GetLastError();
    if (deleteError == ERROR_NOT_FOUND) {
        return true;
    }

    error = L"Windows Credential Manager could not remove the saved speech API key. "
        L"Windows error " + std::to_wstring(deleteError) + L".";
    return false;
}

} // namespace spokenloom::app
