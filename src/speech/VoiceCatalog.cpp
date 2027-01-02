#include "VoiceCatalog.h"

#include <windows.h>
#include <sapi.h>
#include <sphelper.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Media.SpeechSynthesis.h>
#include <winrt/base.h>

#include <wrl/client.h>

#include <utility>

namespace spokenloom::speech {
namespace {

using Microsoft::WRL::ComPtr;

std::wstring takeCoTaskString(LPWSTR value) {
    if (value == nullptr) {
        return {};
    }

    std::wstring result(value);
    CoTaskMemFree(value);
    return result;
}

std::wstring tokenNameFallback(const std::wstring& tokenId, std::size_t index) {
    std::wstring tokenName = tokenId;
    const std::size_t separator = tokenName.find_last_of(L"\\/");
    if (separator != std::wstring::npos && separator + 1 < tokenName.size()) {
        tokenName = tokenName.substr(separator + 1);
    }

    if (!tokenName.empty()) {
        for (wchar_t& character : tokenName) {
            if (character == L'_' || character == L'-') {
                character = L' ';
            }
        }
        return L"Registered voice (" + tokenName + L")";
    }

    return L"Registered SAPI 5 voice " + std::to_wstring(index + 1);
}

std::wstring tokenAttribute(
    ISpObjectToken* token,
    const wchar_t* attributeName) {

    if (token == nullptr || attributeName == nullptr) {
        return {};
    }

    ComPtr<ISpDataKey> attributes;
    if (FAILED(token->OpenKey(L"Attributes", attributes.GetAddressOf())) ||
        attributes == nullptr) {
        return {};
    }

    LPWSTR rawValue = nullptr;
    const HRESULT result =
        attributes->GetStringValue(attributeName, &rawValue);
    if (SUCCEEDED(result)) {
        return takeCoTaskString(rawValue);
    }

    if (rawValue != nullptr) {
        CoTaskMemFree(rawValue);
    }
    return {};
}

std::wstring tokenDescription(ISpObjectToken* token) {
    if (token == nullptr) {
        return {};
    }

    LPWSTR rawDescription = nullptr;
    const HRESULT result = SpGetDescription(token, &rawDescription);

    if (SUCCEEDED(result)) {
        return takeCoTaskString(rawDescription);
    }

    if (rawDescription != nullptr) {
        CoTaskMemFree(rawDescription);
    }
    return {};
}

std::wstring genderName(winrt::Windows::Media::SpeechSynthesis::VoiceGender gender) {
    using winrt::Windows::Media::SpeechSynthesis::VoiceGender;

    switch (gender) {
    case VoiceGender::Female:
        return L"Female";
    case VoiceGender::Male:
        return L"Male";
    default:
        return L"Unknown";
    }
}

} // namespace

std::vector<SpeechVoiceInfo> enumerateSapi5Voices(std::wstring& error) {
    error.clear();
    std::vector<SpeechVoiceInfo> voices;

    ComPtr<IEnumSpObjectTokens> tokens;
    const HRESULT enumResult = SpEnumTokens(
        SPCAT_VOICES,
        nullptr,
        nullptr,
        tokens.GetAddressOf());

    if (FAILED(enumResult)) {
        error = L"Windows could not enumerate SAPI 5 voices.";
        return voices;
    }

    ULONG count = 0;
    const HRESULT countResult = tokens->GetCount(&count);
    if (FAILED(countResult)) {
        error = L"Windows could not count the installed SAPI 5 voices.";
        return voices;
    }

    voices.reserve(count);

    for (ULONG index = 0; index < count; ++index) {
        ComPtr<ISpObjectToken> token;
        if (FAILED(tokens->Item(index, token.GetAddressOf()))) {
            continue;
        }

        LPWSTR rawId = nullptr;
        LPWSTR rawName = nullptr;

        const HRESULT idResult = token->GetId(&rawId);
        const HRESULT nameResult = token->GetStringValue(L"Name", &rawName);

        SpeechVoiceInfo voice;
        voice.engine = SpeechEngineKind::Sapi5;
        voice.id = SUCCEEDED(idResult) ? takeCoTaskString(rawId) : L"";
        if (FAILED(idResult) && rawId != nullptr) {
            CoTaskMemFree(rawId);
        }

        if (SUCCEEDED(nameResult)) {
            voice.displayName = takeCoTaskString(rawName);
        } else if (rawName != nullptr) {
            CoTaskMemFree(rawName);
        }

        // Some third-party SAPI registrations omit the "Name" value.
        // Prefer SAPI's token description, then identify the registration.
        // Never expose a generic "unnamed" voice entry to the user.
        if (voice.displayName.empty()) {
            voice.displayName = tokenDescription(token.Get());
        }
        if (voice.displayName.empty()) {
            voice.displayName = tokenNameFallback(voice.id, index);
        }

        voice.language = tokenAttribute(token.Get(), L"Language");
        voice.vendor = tokenAttribute(token.Get(), L"Vendor");
        voice.gender = tokenAttribute(token.Get(), L"Gender");

        if (voice.id.empty()) {
            continue;
        }

        voices.push_back(std::move(voice));
    }

    return voices;
}

std::vector<SpeechVoiceInfo> enumerateOneCoreVoices(std::wstring& error) {
    error.clear();
    std::vector<SpeechVoiceInfo> voices;

    try {
        const auto installedVoices =
            winrt::Windows::Media::SpeechSynthesis::SpeechSynthesizer::AllVoices();

        voices.reserve(installedVoices.Size());

        std::size_t index = 0;
        for (const auto& installedVoice : installedVoices) {
            SpeechVoiceInfo voice;
            voice.engine = SpeechEngineKind::WindowsOneCore;
            voice.id = installedVoice.Id().c_str();
            voice.displayName = installedVoice.DisplayName().c_str();
            voice.language = installedVoice.Language().c_str();
            if (voice.displayName.empty()) {
                voice.displayName = tokenNameFallback(voice.id, index);
            }
            voice.gender = genderName(installedVoice.Gender());
            voice.description = installedVoice.Description().c_str();
            voice.nativeOneCoreVoice = installedVoice;

            if (!voice.id.empty()) {
                voices.push_back(std::move(voice));
            }
            ++index;
        }
    } catch (const winrt::hresult_error& exception) {
        error = L"Windows OneCore voice discovery failed: ";
        error += exception.message().c_str();
    } catch (...) {
        error = L"Windows OneCore voice discovery failed for an unknown reason.";
    }

    return voices;
}

} // namespace spokenloom::speech
