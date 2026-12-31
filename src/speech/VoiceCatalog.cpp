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
        LPWSTR rawLanguage = nullptr;

        const HRESULT idResult = token->GetId(&rawId);
        const HRESULT nameResult = token->GetStringValue(L"Name", &rawName);
        (void)token->GetStringValue(L"Language", &rawLanguage);

        SpeechVoiceInfo voice;
        voice.engine = SpeechEngineKind::Sapi5;
        voice.id = SUCCEEDED(idResult) ? takeCoTaskString(rawId) : L"";
        voice.displayName = SUCCEEDED(nameResult)
            ? takeCoTaskString(rawName)
            : L"Unnamed SAPI voice";
        voice.language = takeCoTaskString(rawLanguage);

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

        for (const auto& installedVoice : installedVoices) {
            SpeechVoiceInfo voice;
            voice.engine = SpeechEngineKind::WindowsOneCore;
            voice.id = installedVoice.Id().c_str();
            voice.displayName = installedVoice.DisplayName().c_str();
            voice.language = installedVoice.Language().c_str();
            voice.gender = genderName(installedVoice.Gender());
            voice.description = installedVoice.Description().c_str();

            if (!voice.id.empty()) {
                voices.push_back(std::move(voice));
            }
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
