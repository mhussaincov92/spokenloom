#include "SpeechServiceDialog.h"

#include "SpeechCredentialStore.h"
#include "resource.h"

#include "../speech/OpenAiCompatibleRequest.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <cwctype>
#include <string>
#include <utility>
#include <vector>

namespace spokenloom::app {
namespace {

struct SpeechServiceDialogContext {
    speech::OpenAiCompatibleSpeechSettings* settings{nullptr};
    std::wstring* error{nullptr};
};

std::wstring getDialogText(HWND dialog, int controlId) {
    const int length = GetWindowTextLengthW(GetDlgItem(dialog, controlId));
    if (length <= 0) {
        return {};
    }

    std::wstring value(static_cast<std::size_t>(length) + 1U, L'\0');
    GetDlgItemTextW(
        dialog,
        controlId,
        value.data(),
        length + 1);
    value.resize(static_cast<std::size_t>(length));
    return value;
}

std::wstring trim(std::wstring value) {
    const auto nonSpace = [](wchar_t c) {
        return c != L' ' && c != L'\t' && c != L'\r' && c != L'\n';
    };
    const auto first = std::find_if(value.begin(), value.end(), nonSpace);
    const auto last = std::find_if(value.rbegin(), value.rend(), nonSpace).base();
    if (first >= last) {
        return {};
    }
    return std::wstring(first, last);
}

bool isLoopback(const std::wstring& host) {
    std::wstring value = host;
    std::transform(value.begin(), value.end(), value.begin(),
        [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
    return value == L"localhost" ||
        value == L"127.0.0.1" ||
        value == L"::1";
}

void wipe(std::wstring& value) noexcept {
    if (!value.empty()) {
        SecureZeroMemory(value.data(), value.size() * sizeof(wchar_t));
        value.clear();
    }
}

class SensitiveTextWiper final {
public:
    explicit SensitiveTextWiper(std::wstring& value) noexcept : value_(value) {}
    ~SensitiveTextWiper() { wipe(value_); }
    SensitiveTextWiper(const SensitiveTextWiper&) = delete;
    SensitiveTextWiper& operator=(const SensitiveTextWiper&) = delete;
private:
    std::wstring& value_;
};

void updateCredentialStatus(HWND dialog, const std::wstring& baseUrl) {
    std::wstring key;
    std::wstring error;
    const bool loaded = !baseUrl.empty() &&
        loadSpeechApiKey(baseUrl, key, error);
    const bool keyFound = loaded && !key.empty();
    wipe(key);

    const std::wstring statusMessage = !error.empty()
        ? error
        : keyFound
            ? L"A saved API key is available for this endpoint."
            : L"No saved API key is stored for this endpoint.";
    SetDlgItemTextW(
        dialog,
        IDC_SPEECH_SERVICE_API_KEY_STATUS,
        statusMessage.c_str());
}

void showValidationError(HWND dialog, int controlId, const std::wstring& message) {
    MessageBoxW(
        dialog,
        message.c_str(),
        L"Speech service settings",
        MB_OK | MB_ICONWARNING);
    SetFocus(GetDlgItem(dialog, controlId));
}

INT_PTR CALLBACK speechServiceDialogProcedure(
    HWND dialog,
    UINT message,
    WPARAM wParam,
    LPARAM lParam) {

    auto* context = reinterpret_cast<SpeechServiceDialogContext*>(
        GetWindowLongPtrW(dialog, DWLP_USER));

    switch (message) {
    case WM_INITDIALOG: {
        context = reinterpret_cast<SpeechServiceDialogContext*>(lParam);
        SetWindowLongPtrW(
            dialog,
            DWLP_USER,
            reinterpret_cast<LONG_PTR>(context));

        if (context == nullptr || context->settings == nullptr ||
            context->error == nullptr) {
            return FALSE;
        }

        const auto& settings = *context->settings;
        CheckDlgButton(
            dialog,
            IDC_SPEECH_SERVICE_ENABLED,
            settings.enabled ? BST_CHECKED : BST_UNCHECKED);
        SetDlgItemTextW(
            dialog,
            IDC_SPEECH_SERVICE_BASE_URL,
            settings.baseUrl.empty()
                ? L"http://127.0.0.1:8880/v1"
                : settings.baseUrl.c_str());
        SetDlgItemTextW(
            dialog,
            IDC_SPEECH_SERVICE_MODEL,
            settings.model.empty() ? L"kokoro" : settings.model.c_str());
        SetDlgItemTextW(
            dialog,
            IDC_SPEECH_SERVICE_VOICE,
            settings.voice.empty() ? L"bf_george" : settings.voice.c_str());
        SetDlgItemTextW(
            dialog,
            IDC_SPEECH_SERVICE_INSTRUCTIONS,
            settings.instructions.c_str());
        CheckDlgButton(
            dialog,
            IDC_SPEECH_SERVICE_SEND_SPEED,
            settings.sendSpeed ? BST_CHECKED : BST_UNCHECKED);

        const std::wstring speedText =
            std::to_wstring(settings.speed);
        SetDlgItemTextW(
            dialog,
            IDC_SPEECH_SERVICE_SPEED,
            speedText.c_str());
        SetDlgItemTextW(dialog, IDC_SPEECH_SERVICE_API_KEY, L"");
        CheckDlgButton(dialog, IDC_SPEECH_SERVICE_CLEAR_KEY, BST_UNCHECKED);
        updateCredentialStatus(
            dialog,
            getDialogText(dialog, IDC_SPEECH_SERVICE_BASE_URL));
        return TRUE;
    }

    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDC_SPEECH_SERVICE_BASE_URL:
            if (HIWORD(wParam) == EN_KILLFOCUS) {
                updateCredentialStatus(
                    dialog,
                    trim(getDialogText(dialog, IDC_SPEECH_SERVICE_BASE_URL)));
            }
            return FALSE;

        case IDCANCEL:
            EndDialog(dialog, IDCANCEL);
            return TRUE;

        case IDOK: {
            if (context == nullptr || context->settings == nullptr ||
                context->error == nullptr) {
                EndDialog(dialog, IDCANCEL);
                return TRUE;
            }

            speech::OpenAiCompatibleSpeechSettings proposed;
            proposed.enabled =
                IsDlgButtonChecked(dialog, IDC_SPEECH_SERVICE_ENABLED) ==
                BST_CHECKED;
            proposed.baseUrl =
                trim(getDialogText(dialog, IDC_SPEECH_SERVICE_BASE_URL));
            proposed.model =
                trim(getDialogText(dialog, IDC_SPEECH_SERVICE_MODEL));
            proposed.voice =
                trim(getDialogText(dialog, IDC_SPEECH_SERVICE_VOICE));
            proposed.instructions =
                trim(getDialogText(dialog, IDC_SPEECH_SERVICE_INSTRUCTIONS));
            proposed.sendSpeed =
                IsDlgButtonChecked(dialog, IDC_SPEECH_SERVICE_SEND_SPEED) ==
                BST_CHECKED;

            const std::wstring speedText =
                trim(getDialogText(dialog, IDC_SPEECH_SERVICE_SPEED));
            wchar_t* speedEnd = nullptr;
            const double speed = speedText.empty()
                ? 1.0
                : std::wcstod(speedText.c_str(), &speedEnd);
            if (proposed.sendSpeed &&
                (speedText.empty() ||
                 speedEnd == speedText.c_str() ||
                 *speedEnd != L'\0' ||
                 !std::isfinite(speed) ||
                 speed < 0.25 ||
                 speed > 4.0)) {
                showValidationError(
                    dialog,
                    IDC_SPEECH_SERVICE_SPEED,
                    L"Enter a speed between 0.25 and 4.0. "
                    L"Most services use 1.0 as normal speed.");
                return TRUE;
            }
            proposed.speed = proposed.sendSpeed ? speed : 1.0;

            std::wstring typedApiKey =
                getDialogText(dialog, IDC_SPEECH_SERVICE_API_KEY);
            SensitiveTextWiper typedApiKeyWiper(typedApiKey);
            const bool clearKey =
                IsDlgButtonChecked(dialog, IDC_SPEECH_SERVICE_CLEAR_KEY) ==
                BST_CHECKED;

            speech::OpenAiCompatibleEndpoint endpoint;
            std::wstring endpointError;
            if (proposed.enabled) {
                if (proposed.model.empty()) {
                    showValidationError(
                        dialog,
                        IDC_SPEECH_SERVICE_MODEL,
                        L"Enter the speech model name supplied by your service.");
                    wipe(typedApiKey);
                    return TRUE;
                }
                if (proposed.voice.empty()) {
                    showValidationError(
                        dialog,
                        IDC_SPEECH_SERVICE_VOICE,
                        L"Enter the voice name supported by your service.");
                    wipe(typedApiKey);
                    return TRUE;
                }
                if (!speech::resolveOpenAiCompatibleEndpoint(
                        proposed.baseUrl,
                        endpoint,
                        endpointError)) {
                    showValidationError(
                        dialog,
                        IDC_SPEECH_SERVICE_BASE_URL,
                        endpointError);
                    return TRUE;
                }
            }

            if (proposed.enabled &&
                typedApiKey.empty() &&
                clearKey &&
                !isLoopback(endpoint.host)) {
                showValidationError(
                    dialog,
                    IDC_SPEECH_SERVICE_API_KEY,
                    L"Removing this key would leave the remote service enabled without authentication. "
                    L"Enter a replacement key, or disable the provider before removing its saved key.");
                return TRUE;
            }

            if (!typedApiKey.empty()) {
                std::wstring credentialError;
                std::wstring keyCopy = typedApiKey;
                const bool saved = saveSpeechApiKey(
                    proposed.baseUrl,
                    std::move(keyCopy),
                    credentialError);
                if (!saved) {
                    *context->error = credentialError;
                    showValidationError(
                        dialog,
                        IDC_SPEECH_SERVICE_API_KEY,
                        credentialError);
                    return TRUE;
                }
            } else if (clearKey) {
                std::wstring credentialError;
                if (!deleteSpeechApiKey(
                        proposed.baseUrl,
                        credentialError)) {
                    *context->error = credentialError;
                    showValidationError(
                        dialog,
                        IDC_SPEECH_SERVICE_API_KEY,
                        credentialError);
                    return TRUE;
                }
            } else if (proposed.enabled &&
                       !isLoopback(endpoint.host)) {
                std::wstring existingKey;
                std::wstring credentialError;
                const bool loaded = loadSpeechApiKey(
                    proposed.baseUrl,
                    existingKey,
                    credentialError);
                const bool keyExists = loaded && !existingKey.empty();
                wipe(existingKey);
                if (!loaded || !keyExists) {
                    const std::wstring credentialMessage = !credentialError.empty()
                        ? credentialError
                        : L"A remote speech service needs an API key. "
                          L"Enter one here, or use a loopback local service without a key.";
                    *context->error = credentialMessage;
                    showValidationError(
                        dialog,
                        IDC_SPEECH_SERVICE_API_KEY,
                        credentialMessage);
                    return TRUE;
                }
            }

            wipe(typedApiKey);
            *context->settings = std::move(proposed);
            context->error->clear();
            EndDialog(dialog, IDOK);
            return TRUE;
        }

        default:
            break;
        }
        break;

    default:
        break;
    }

    return FALSE;
}

} // namespace

INT_PTR showSpeechServiceDialog(
    HINSTANCE instance,
    HWND owner,
    speech::OpenAiCompatibleSpeechSettings& settings,
    std::wstring& error) {

    SpeechServiceDialogContext context{&settings, &error};
    return DialogBoxParamW(
        instance,
        MAKEINTRESOURCEW(IDD_SPEECH_SERVICE),
        owner,
        speechServiceDialogProcedure,
        reinterpret_cast<LPARAM>(&context));
}

} // namespace spokenloom::app
