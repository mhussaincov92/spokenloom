#include "SpeechServiceDialog.h"

#include "SpeechCredentialStore.h"
#include "LiveRegionAnnouncer.h"
#include "resource.h"

#include "../speech/OpenAiCompatibleRequest.h"
#include "../speech/OpenAiCompatibleDiscovery.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <cwctype>
#include <string>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace spokenloom::app {
namespace {

struct SpeechServiceDialogContext {
    speech::OpenAiCompatibleSpeechSettings* settings{nullptr};
    std::wstring* error{nullptr};
    LiveRegionAnnouncer discoveryAnnouncer;
    bool metadataChecked{false};
    bool speechSupportKnown{false};
    bool speechCapable{false};
    bool checkedOllamaModel{false};
    bool checkedLlamaCppModel{false};
    std::wstring checkedBaseUrl;
    std::wstring checkedModel;
    std::vector<speech::LocalOllamaService> localOllamaServers;
    std::mutex scanResultMutex;
    std::vector<speech::LocalOllamaService> completedNetworkScan;
    std::wstring networkScanError;
    bool networkScanSucceeded{false};
    std::jthread networkScanWorker;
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

bool isLocalOrPrivateHost(const std::wstring& host) {
    return speech::isLocalOpenAiCompatibleScope(
        speech::classifyOpenAiCompatibleHost(host));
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

void updateEndpointScopeStatus(HWND dialog, const std::wstring& baseUrl) {
    std::wstring status;
    switch (speech::classifyOpenAiCompatibleBaseUrl(baseUrl)) {
    case speech::OpenAiCompatibleNetworkScope::Loopback:
        status = L"Location: This PC only. Loopback means the service runs on this computer.";
        break;
    case speech::OpenAiCompatibleNetworkScope::PrivateNetwork:
        status = L"Location: Private LAN/VPN. Book text will go to another device on your private network.";
        break;
    case speech::OpenAiCompatibleNetworkScope::PublicNetwork:
        status = L"Location: Public IP address. Book text will leave your private network; HTTPS and an API key are required.";
        break;
    case speech::OpenAiCompatibleNetworkScope::UnclassifiedHost:
    default:
        status = L"Location: Not confirmed as local. Treat this hostname as remote; HTTPS and an API key are required.";
        break;
    }
    SetDlgItemTextW(dialog, IDC_SPEECH_SERVICE_SCOPE_STATUS, status.c_str());
}

void updateDiscoveredOllamaScopeStatus(
    HWND dialog,
    const speech::LocalOllamaService& service) {

    if (service.isThisComputer) {
        SetDlgItemTextW(
            dialog,
            IDC_SPEECH_SERVICE_SCOPE_STATUS,
            L"Location: This PC. Ollama is listening on this computer's private network interface; book text stays on this computer.");
        return;
    }
    updateEndpointScopeStatus(dialog, service.baseUrl);
}

void populateLocalOllamaServers(
    HWND dialog,
    SpeechServiceDialogContext& context) {

    const HWND combo = GetDlgItem(dialog, IDC_SPEECH_SERVICE_LOCAL_SERVERS);
    if (combo == nullptr) return;
    SendMessageW(combo, CB_RESETCONTENT, 0, 0);

    for (std::size_t index = 0; index < context.localOllamaServers.size(); ++index) {
        const auto& service = context.localOllamaServers[index];
        const bool thisComputer = service.isThisComputer ||
            speech::classifyOpenAiCompatibleBaseUrl(service.baseUrl) ==
                speech::OpenAiCompatibleNetworkScope::Loopback;
        const std::wstring label =
            (thisComputer ? L"Ollama on this PC — " : L"Ollama on private network — ") +
            service.baseUrl + L" (" +
            std::to_wstring(service.installedModels.size()) + L" installed models)";
        const LRESULT item = SendMessageW(
            combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
        if (item != CB_ERR && item != CB_ERRSPACE) {
            SendMessageW(
                combo, CB_SETITEMDATA,
                static_cast<WPARAM>(item),
                static_cast<LPARAM>(index));
        }
    }

    if (!context.localOllamaServers.empty()) {
        SendMessageW(combo, CB_SETCURSEL, 0, 0);
    }
}

void setDiscoveryStatus(
    HWND dialog,
    SpeechServiceDialogContext& context,
    const std::wstring& message);

constexpr UINT kLocalOllamaScanCompletedMessage = WM_APP + 0x46;

void startLocalOllamaNetworkScan(
    HWND dialog,
    SpeechServiceDialogContext& context) {

    if (context.networkScanWorker.joinable()) {
        context.networkScanWorker.request_stop();
        context.networkScanWorker.join();
    }

    {
        std::lock_guard<std::mutex> lock(context.scanResultMutex);
        context.networkScanSucceeded = false;
        context.networkScanError.clear();
        context.completedNetworkScan.clear();
    }

    EnableWindow(GetDlgItem(dialog, IDC_SPEECH_SERVICE_SCAN_LOCAL), FALSE);
    setDiscoveryStatus(
        dialog,
        context,
        L"Scanning the current private Wi-Fi/Ethernet IPv4 segment for Ollama on port 11434. "
        L"Only local-network addresses are checked; public internet addresses are never scanned.");

    context.networkScanWorker = std::jthread(
        [dialog, &context](std::stop_token stopToken) {
            std::vector<speech::LocalOllamaService> discovered;
            std::wstring error;
            bool succeeded = false;
            try {
                succeeded = speech::scanLocalNetworkForOllama(
                    discovered, stopToken, error);
            } catch (...) {
                error = L"The local Ollama scan failed unexpectedly.";
            }

            {
                std::lock_guard<std::mutex> lock(context.scanResultMutex);
                context.completedNetworkScan = std::move(discovered);
                context.networkScanError = std::move(error);
                context.networkScanSucceeded = succeeded;
            }

            if (!stopToken.stop_requested()) {
                (void)PostMessageW(
                    dialog,
                    kLocalOllamaScanCompletedMessage,
                    0,
                    0);
            }
        });
}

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


void setDiscoveryStatus(
    HWND dialog,
    SpeechServiceDialogContext& context,
    const std::wstring& message) {

    SetDlgItemTextW(
        dialog,
        IDC_SPEECH_SERVICE_DISCOVERY_STATUS,
        message.c_str());
    context.discoveryAnnouncer.announce();
}

void populateEditableCombo(
    HWND dialog,
    int controlId,
    const std::vector<std::wstring>& items,
    const std::wstring& currentValue) {

    const HWND combo = GetDlgItem(dialog, controlId);
    if (combo == nullptr) return;
    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    for (const auto& item : items) {
        SendMessageW(
            combo,
            CB_ADDSTRING,
            0,
            reinterpret_cast<LPARAM>(item.c_str()));
    }
    SetWindowTextW(combo, currentValue.c_str());
}

std::wstring chooseDefaultVoice(
    const std::vector<std::wstring>& voices,
    const std::wstring& currentVoice) {

    if (!currentVoice.empty() &&
        std::find(voices.begin(), voices.end(), currentVoice) != voices.end()) {
        return currentVoice;
    }
    const auto defaultVoice = std::find(voices.begin(), voices.end(), L"default");
    if (defaultVoice != voices.end()) return *defaultVoice;
    return voices.empty() ? currentVoice : voices.front();
}

void enableGenericSpeechControls(HWND dialog) {
    EnableWindow(GetDlgItem(dialog, IDC_SPEECH_SERVICE_SEND_SPEED), TRUE);
    EnableWindow(GetDlgItem(dialog, IDC_SPEECH_SERVICE_SPEED_LABEL), TRUE);
    EnableWindow(GetDlgItem(dialog, IDC_SPEECH_SERVICE_SPEED), TRUE);
    EnableWindow(GetDlgItem(dialog, IDC_SPEECH_SERVICE_INSTRUCTIONS), TRUE);
}

void applyOllamaSpeechControls(HWND dialog) {
    CheckDlgButton(dialog, IDC_SPEECH_SERVICE_SEND_SPEED, BST_UNCHECKED);
    SetDlgItemTextW(dialog, IDC_SPEECH_SERVICE_SPEED, L"1.0");
    EnableWindow(GetDlgItem(dialog, IDC_SPEECH_SERVICE_SEND_SPEED), FALSE);
    EnableWindow(GetDlgItem(dialog, IDC_SPEECH_SERVICE_SPEED_LABEL), FALSE);
    EnableWindow(GetDlgItem(dialog, IDC_SPEECH_SERVICE_SPEED), FALSE);
    EnableWindow(GetDlgItem(dialog, IDC_SPEECH_SERVICE_INSTRUCTIONS), FALSE);
}

void applyLlamaCppSpeechControls(HWND dialog) {
    // llama.cpp documents the instructions field as ignored. Do not present
    // a non-functional setting once /props has confirmed a TTS model.
    SetDlgItemTextW(dialog, IDC_SPEECH_SERVICE_INSTRUCTIONS, L"");
    EnableWindow(GetDlgItem(dialog, IDC_SPEECH_SERVICE_INSTRUCTIONS_LABEL), FALSE);
    EnableWindow(GetDlgItem(dialog, IDC_SPEECH_SERVICE_INSTRUCTIONS), FALSE);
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

        const bool liveRegionAttached = context->discoveryAnnouncer.attach(
            GetDlgItem(dialog, IDC_SPEECH_SERVICE_DISCOVERY_STATUS));
        SetDlgItemTextW(
            dialog,
            IDC_SPEECH_SERVICE_DISCOVERY_STATUS,
            L"Use Check service / load models to discover available models and, when supported, speech voices.");
        if (!liveRegionAttached) {
            // The announcer retains the control handle and emits the MSAA
            // name-change fallback when UIA live-region setup is unavailable.
            context->discoveryAnnouncer.announce();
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
                ? L"http://127.0.0.1:11434/v1"
                : settings.baseUrl.c_str());
        SetDlgItemTextW(
            dialog,
            IDC_SPEECH_SERVICE_MODEL,
            settings.model.c_str());
        SetDlgItemTextW(
            dialog,
            IDC_SPEECH_SERVICE_VOICE,
            settings.voice.c_str());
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
        const std::wstring initialBaseUrl =
            getDialogText(dialog, IDC_SPEECH_SERVICE_BASE_URL);
        updateCredentialStatus(dialog, initialBaseUrl);
        updateEndpointScopeStatus(dialog, initialBaseUrl);

        // Lantern-style quick detection, restricted to this PC's loopback
        // Ollama listener. Broader LAN discovery is always user-triggered.
        speech::LocalOllamaService localOllama;
        bool localOllamaFound = false;
        std::wstring localOllamaError;
        if (speech::detectLocalOllama(
                localOllama, localOllamaFound, localOllamaError) &&
            localOllamaFound) {
            context->localOllamaServers.push_back(std::move(localOllama));
            populateLocalOllamaServers(dialog, *context);
            if (settings.baseUrl.empty()) {
                const auto& detected = context->localOllamaServers.front();
                SetDlgItemTextW(
                    dialog, IDC_SPEECH_SERVICE_BASE_URL, detected.baseUrl.c_str());
                updateCredentialStatus(dialog, detected.baseUrl);
                updateEndpointScopeStatus(dialog, detected.baseUrl);
            }
            setDiscoveryStatus(
                dialog, *context,
                L"Ollama detected on this PC at http://127.0.0.1:11434. "
                L"Loading installed models and checking which one supports speech.");
            if (settings.baseUrl.empty()) {
                (void)PostMessageW(
                    dialog,
                    WM_COMMAND,
                    MAKEWPARAM(IDC_SPEECH_SERVICE_CHECK, BN_CLICKED),
                    reinterpret_cast<LPARAM>(GetDlgItem(dialog, IDC_SPEECH_SERVICE_CHECK)));
            }
        } else if (settings.baseUrl.empty()) {
            setDiscoveryStatus(
                dialog, *context,
                L"Ollama was not found on this PC. Start Ollama, scan the private network, or enter a service URL.");
        }
        return TRUE;
    }

    case kLocalOllamaScanCompletedMessage:
        if (context != nullptr) {
            if (context->networkScanWorker.joinable()) {
                context->networkScanWorker.join();
            }
            std::vector<speech::LocalOllamaService> discovered;
            std::wstring scanError;
            bool scanSucceeded = false;
            {
                std::lock_guard<std::mutex> lock(context->scanResultMutex);
                discovered = std::move(context->completedNetworkScan);
                scanError = std::move(context->networkScanError);
                scanSucceeded = context->networkScanSucceeded;
            }
            EnableWindow(GetDlgItem(dialog, IDC_SPEECH_SERVICE_SCAN_LOCAL), TRUE);
            if (!scanSucceeded) {
                setDiscoveryStatus(
                    dialog, *context,
                    scanError.empty()
                        ? L"The local Ollama scan did not complete."
                        : scanError);
                return TRUE;
            }

            context->localOllamaServers = std::move(discovered);
            populateLocalOllamaServers(dialog, *context);
            if (context->localOllamaServers.empty()) {
                setDiscoveryStatus(
                    dialog, *context,
                    L"No Ollama server was found on the scanned private IPv4 segment. "
                    L"Confirm that Ollama is running and configured to listen on the LAN "
                    L"(the default is usually loopback only).");
            } else {
                const auto& first = context->localOllamaServers.front();
                SetDlgItemTextW(
                    dialog, IDC_SPEECH_SERVICE_BASE_URL, first.baseUrl.c_str());
                SetDlgItemTextW(dialog, IDC_SPEECH_SERVICE_MODEL, L"");
                SetDlgItemTextW(dialog, IDC_SPEECH_SERVICE_VOICE, L"default");
                updateDiscoveredOllamaScopeStatus(dialog, first);
                updateCredentialStatus(dialog, first.baseUrl);
                setDiscoveryStatus(
                    dialog, *context,
                    L"Found " + std::to_wstring(context->localOllamaServers.size()) +
                    L" Ollama server(s). " +
                    getDialogText(dialog, IDC_SPEECH_SERVICE_SCOPE_STATUS) +
                    L" Select another result "
                    L"from the discovered-server list or check this service.");
            }
        }
        return TRUE;

    case WM_DESTROY:
        if (context != nullptr && context->networkScanWorker.joinable()) {
            context->networkScanWorker.request_stop();
            context->networkScanWorker.join();
        }
        return FALSE;

    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDC_SPEECH_SERVICE_BASE_URL:
            if (context != nullptr && HIWORD(wParam) == EN_CHANGE) {
                context->metadataChecked = false;
                context->speechSupportKnown = false;
                context->speechCapable = false;
                context->checkedOllamaModel = false;
                context->checkedLlamaCppModel = false;
                context->checkedBaseUrl.clear();
                context->checkedModel.clear();
                enableGenericSpeechControls(dialog);
                updateEndpointScopeStatus(
                    dialog, trim(getDialogText(dialog, IDC_SPEECH_SERVICE_BASE_URL)));
            }
            if (HIWORD(wParam) == EN_KILLFOCUS) {
                updateCredentialStatus(
                    dialog,
                    trim(getDialogText(dialog, IDC_SPEECH_SERVICE_BASE_URL)));
                if (context != nullptr && !context->metadataChecked) {
                    const std::wstring scopeText =
                        getDialogText(dialog, IDC_SPEECH_SERVICE_SCOPE_STATUS);
                    setDiscoveryStatus(
                        dialog, *context,
                        L"Endpoint location: " + scopeText +
                        L" Check the service again to refresh model and voice capabilities.");
                }
            }
            return FALSE;

        case IDC_SPEECH_SERVICE_MODEL:
            if (context != nullptr &&
                (HIWORD(wParam) == CBN_SELCHANGE ||
                 HIWORD(wParam) == CBN_EDITCHANGE)) {
                context->metadataChecked = false;
                context->speechSupportKnown = false;
                context->speechCapable = false;
                context->checkedOllamaModel = false;
                context->checkedLlamaCppModel = false;
                context->checkedModel.clear();
                enableGenericSpeechControls(dialog);
                SetDlgItemTextW(
                    dialog,
                    IDC_SPEECH_SERVICE_DISCOVERY_STATUS,
                    L"The selected model changed. Check the service again to refresh its speech capabilities.");
            }
            if (context != nullptr &&
                HIWORD(wParam) == CBN_KILLFOCUS &&
                !context->metadataChecked) {
                setDiscoveryStatus(
                    dialog, *context,
                    L"The selected model changed. Check the service again to refresh its speech capabilities.");
            }
            return FALSE;

        case IDC_SPEECH_SERVICE_SCAN_LOCAL:
            if (HIWORD(wParam) == BN_CLICKED && context != nullptr) {
                startLocalOllamaNetworkScan(dialog, *context);
                return TRUE;
            }
            return FALSE;

        case IDC_SPEECH_SERVICE_LOCAL_SERVERS:
            if (HIWORD(wParam) == CBN_SELCHANGE && context != nullptr) {
                const HWND combo = GetDlgItem(dialog, IDC_SPEECH_SERVICE_LOCAL_SERVERS);
                const LRESULT selection = SendMessageW(combo, CB_GETCURSEL, 0, 0);
                if (selection != CB_ERR) {
                    const LRESULT itemData = SendMessageW(
                        combo, CB_GETITEMDATA, static_cast<WPARAM>(selection), 0);
                    if (itemData >= 0 &&
                        static_cast<std::size_t>(itemData) < context->localOllamaServers.size()) {
                        const auto& service =
                            context->localOllamaServers[static_cast<std::size_t>(itemData)];
                        SetDlgItemTextW(
                            dialog, IDC_SPEECH_SERVICE_BASE_URL, service.baseUrl.c_str());
                        SetDlgItemTextW(dialog, IDC_SPEECH_SERVICE_MODEL, L"");
                        SetDlgItemTextW(dialog, IDC_SPEECH_SERVICE_VOICE, L"default");
                        updateDiscoveredOllamaScopeStatus(dialog, service);
                        updateCredentialStatus(dialog, service.baseUrl);
                        context->metadataChecked = false;
                        context->speechSupportKnown = false;
                        context->speechCapable = false;
                        context->checkedBaseUrl.clear();
                        context->checkedModel.clear();
                        setDiscoveryStatus(
                            dialog, *context,
                            L"Local Ollama server selected. " +
                            getDialogText(dialog, IDC_SPEECH_SERVICE_SCOPE_STATUS) +
                            L" Check the service to load models and voices.");
                    }
                }
                return TRUE;
            }
            return FALSE;

        case IDC_SPEECH_SERVICE_CHECK:
            if (HIWORD(wParam) == BN_CLICKED) {
                if (context == nullptr || context->settings == nullptr) {
                    return TRUE;
                }

                const std::wstring baseUrl =
                    trim(getDialogText(dialog, IDC_SPEECH_SERVICE_BASE_URL));
                std::wstring model =
                    trim(getDialogText(dialog, IDC_SPEECH_SERVICE_MODEL));
                const std::wstring currentVoice =
                    trim(getDialogText(dialog, IDC_SPEECH_SERVICE_VOICE));

                std::wstring typedKey =
                    getDialogText(dialog, IDC_SPEECH_SERVICE_API_KEY);
                SensitiveTextWiper typedKeyWiper(typedKey);
                std::wstring discoveryKey = typedKey;
                SensitiveTextWiper discoveryKeyWiper(discoveryKey);
                if (discoveryKey.empty()) {
                    std::wstring credentialError;
                    (void)loadSpeechApiKey(baseUrl, discoveryKey, credentialError);
                }

                setDiscoveryStatus(
                    dialog, *context,
                    L"Checking the service and loading its model list...");
                context->metadataChecked = false;
                context->speechSupportKnown = false;
                context->speechCapable = false;
                context->checkedOllamaModel = false;
                context->checkedLlamaCppModel = false;
                context->checkedBaseUrl.clear();
                context->checkedModel.clear();
                enableGenericSpeechControls(dialog);

                std::vector<std::wstring> modelIds;
                std::wstring discoveryError;
                if (!speech::discoverOpenAiCompatibleModels(
                        baseUrl, discoveryKey, modelIds, discoveryError)) {
                    setDiscoveryStatus(
                        dialog, *context,
                        L"Service discovery failed. " + discoveryError);
                    return TRUE;
                }

                speech::OllamaSpeechCapabilities capabilities;
                std::wstring capabilityError;
                bool metadataLoaded = false;
                speech::OpenAiCompatibleEndpoint resolvedEndpoint;
                std::wstring resolvedEndpointError;
                const bool isOllamaDefaultPort =
                    speech::resolveOpenAiCompatibleEndpoint(
                        baseUrl, resolvedEndpoint, resolvedEndpointError) &&
                    resolvedEndpoint.port == 11434U;

                if (model.empty() && !modelIds.empty() && isOllamaDefaultPort) {
                    // Ollama may list chat and speech models together. Inspect
                    // a bounded number of installed models and select the first
                    // one whose /api/show metadata explicitly advertises speech.
                    const std::size_t inspectCount =
                        (std::min)(modelIds.size(), static_cast<std::size_t>(16U));
                    for (std::size_t index = 0; index < inspectCount; ++index) {
                        speech::OllamaSpeechCapabilities candidate;
                        std::wstring candidateError;
                        if (!speech::queryOllamaSpeechCapabilities(
                                baseUrl, modelIds[index], discoveryKey,
                                candidate, candidateError)) {
                            if (capabilityError.empty()) capabilityError = candidateError;
                            continue;
                        }
                        if (!metadataLoaded) {
                            capabilities = candidate;
                            model = modelIds[index];
                            metadataLoaded = true;
                        }
                        if (candidate.speechSupportKnown && candidate.speechCapable) {
                            capabilities = std::move(candidate);
                            model = modelIds[index];
                            capabilityError.clear();
                            break;
                        }
                    }
                    if (model.empty()) model = modelIds.front();
                } else {
                    if (model.empty() && !modelIds.empty()) model = modelIds.front();
                    if (isOllamaDefaultPort && !model.empty()) {
                        metadataLoaded = speech::queryOllamaSpeechCapabilities(
                            baseUrl, model, discoveryKey, capabilities, capabilityError);
                    }
                }

                populateEditableCombo(
                    dialog, IDC_SPEECH_SERVICE_MODEL, modelIds, model);

                if (model.empty()) {
                    setDiscoveryStatus(
                        dialog, *context,
                        modelIds.empty()
                            ? L"The service responded, but it did not list any installed models."
                            : L"The service responded and its model list was loaded. Select or enter a model.");
                    return TRUE;
                }

                if (!metadataLoaded && !model.empty()) {
                    speech::LlamaCppSpeechCapabilities llamaCapabilities;
                    std::wstring llamaError;
                    const bool llamaMetadataLoaded =
                        speech::queryLlamaCppSpeechCapabilities(
                            baseUrl, model, discoveryKey,
                            llamaCapabilities, llamaError);

                    if (llamaMetadataLoaded &&
                        llamaCapabilities.speechSupportKnown &&
                        llamaCapabilities.speechCapable) {
                        context->metadataChecked = true;
                        context->speechSupportKnown = true;
                        context->speechCapable = true;
                        context->checkedLlamaCppModel = true;
                        context->checkedOllamaModel = false;
                        context->checkedBaseUrl = baseUrl;
                        context->checkedModel = model;

                        const std::wstring selectedVoice = llamaCapabilities.voices.empty()
                            ? std::wstring{}
                            : chooseDefaultVoice(llamaCapabilities.voices, currentVoice);
                        populateEditableCombo(
                            dialog, IDC_SPEECH_SERVICE_VOICE,
                            llamaCapabilities.voices, selectedVoice);
                        applyLlamaCppSpeechControls(dialog);

                        const std::wstring voiceSummary = llamaCapabilities.voices.empty()
                            ? L"No named voices were published. Leave Voice blank to use the model's default voice."
                            : std::to_wstring(llamaCapabilities.voices.size()) +
                                L" named voices were loaded.";
                        setDiscoveryStatus(
                            dialog, *context,
                            L"llama.cpp confirms that this model can generate audio. " +
                            voiceSummary +
                            L" WAV output is supported. Adjustable speed is model-dependent; "
                            L"a model that does not support it may return an HTTP 400 error. "
                            L"Custom instructions are ignored by llama.cpp and have been disabled.");
                        return TRUE;
                    }

                    if (llamaMetadataLoaded &&
                        llamaCapabilities.speechSupportKnown &&
                        !llamaCapabilities.speechCapable) {
                        context->metadataChecked = true;
                        context->speechSupportKnown = true;
                        context->speechCapable = false;
                        context->checkedOllamaModel = false;
                        context->checkedLlamaCppModel = true;
                        context->checkedBaseUrl = baseUrl;
                        context->checkedModel = model;
                        setDiscoveryStatus(
                            dialog, *context,
                            L"llama.cpp explicitly lists this model without audio output. "
                            L"Choose a speech-capable model before enabling this provider.");
                        return TRUE;
                    }

                    if (llamaMetadataLoaded && llamaCapabilities.metadataAvailable) {
                        context->metadataChecked = true;
                        context->speechSupportKnown = false;
                        context->speechCapable = false;
                        context->checkedOllamaModel = false;
                        context->checkedLlamaCppModel = true;
                        context->checkedBaseUrl = baseUrl;
                        context->checkedModel = model;
                        const std::wstring status =
                            L"llama.cpp metadata did not confirm whether this model can generate audio. "
                            L"Speech capability remains unknown. You can enter a model and voice manually. " +
                            llamaError;
                        setDiscoveryStatus(dialog, *context, status);
                        return TRUE;
                    }
                    if (!llamaError.empty()) capabilityError = llamaError;
                }

                if (!metadataLoaded) {
                    const std::wstring status =
                        L"Model list loaded (" + std::to_wstring(modelIds.size()) +
                        L" models). No explicit speech-capability metadata was found. "
                        L"Support remains unknown; you can enter a model and voice manually. " +
                        capabilityError;
                    setDiscoveryStatus(dialog, *context, status);
                    return TRUE;
                }

                context->metadataChecked = true;
                context->speechSupportKnown = capabilities.speechSupportKnown;
                context->speechCapable = capabilities.speechCapable;
                context->checkedOllamaModel = true;
                context->checkedLlamaCppModel = false;
                context->checkedBaseUrl = baseUrl;
                context->checkedModel = model;

                if (!capabilities.speechSupportKnown) {
                    setDiscoveryStatus(
                        dialog, *context,
                        L"Model list loaded. This response did not explicitly report speech capability. "
                        L"Spokenloom will keep support marked as unknown rather than guessing.");
                    return TRUE;
                }

                if (!capabilities.speechCapable) {
                    setDiscoveryStatus(
                        dialog, *context,
                        L"This model does not advertise speech capability. Choose a speech model before enabling this provider.");
                    return TRUE;
                }

                const std::wstring selectedVoice =
                    chooseDefaultVoice(capabilities.voices, currentVoice);
                populateEditableCombo(
                    dialog, IDC_SPEECH_SERVICE_VOICE,
                    capabilities.voices, selectedVoice);
                applyOllamaSpeechControls(dialog);

                const std::wstring voiceSummary = capabilities.voices.empty()
                    ? L"No voice list was supplied; the service's default voice remains available."
                    : std::to_wstring(capabilities.voices.size()) +
                        L" voices loaded. Choose one from the Voice selector.";
                setDiscoveryStatus(
                    dialog, *context,
                    L"Ollama confirms this is a speech-capable model. WAV and PCM output are supported. "
                    L"Adjustable speed and custom instructions are not supported by this model. " +
                    voiceSummary);
                return TRUE;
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
            const bool sameCheckedModel =
                context->metadataChecked &&
                context->checkedBaseUrl == proposed.baseUrl &&
                context->checkedModel == proposed.model;
            if (proposed.enabled &&
                sameCheckedModel &&
                context->speechSupportKnown &&
                !context->speechCapable) {
                showValidationError(
                    dialog,
                    IDC_SPEECH_SERVICE_MODEL,
                    L"The selected model does not advertise speech capability. Choose a speech-capable model and check the service again.");
                return TRUE;
            }
            if (proposed.enabled &&
                sameCheckedModel &&
                context->checkedOllamaModel &&
                context->speechSupportKnown &&
                context->speechCapable) {
                // Ollama's speech endpoint currently accepts speed=1 only
                // and does not support custom instruction text.
                proposed.sendSpeed = false;
                proposed.speed = 1.0;
                proposed.instructions.clear();
            } else if (proposed.enabled &&
                       sameCheckedModel &&
                       context->checkedLlamaCppModel &&
                       context->speechSupportKnown &&
                       context->speechCapable) {
                // llama.cpp documents instructions as ignored.
                proposed.instructions.clear();
            }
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
                    if (sameCheckedModel &&
                        context->speechSupportKnown &&
                        context->speechCapable &&
                        context->checkedOllamaModel) {
                        proposed.voice = L"default";
                    } else if (sameCheckedModel &&
                               context->speechSupportKnown &&
                               context->speechCapable &&
                               context->checkedLlamaCppModel) {
                        // llama.cpp chooses the model's default voice when the
                        // voice field is omitted, including models without a
                        // predefined /props voice list.
                    } else {
                        showValidationError(
                            dialog,
                            IDC_SPEECH_SERVICE_VOICE,
                            L"Enter the voice name supported by your service.");
                        wipe(typedApiKey);
                        return TRUE;
                    }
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

            const bool endpointIsThisComputer = std::any_of(
                context->localOllamaServers.begin(),
                context->localOllamaServers.end(),
                [&proposed](const speech::LocalOllamaService& service) {
                    return service.isThisComputer && service.baseUrl == proposed.baseUrl;
                });
            const auto endpointScope = proposed.enabled
                ? speech::classifyOpenAiCompatibleBaseUrl(proposed.baseUrl)
                : speech::OpenAiCompatibleNetworkScope::UnclassifiedHost;
            if (proposed.enabled &&
                !endpointIsThisComputer &&
                endpointScope == speech::OpenAiCompatibleNetworkScope::PrivateNetwork) {
                const int confirm = MessageBoxW(
                    dialog,
                    L"This address is on a private LAN/VPN, but it is not this PC. "
                    L"Spokenloom will send the book text to that other device. "
                    L"This does not mean the service is on the public internet, but "
                    L"other devices that can reach the server may also be able to use it. "
                    L"Continue with this private-network service?",
                    L"Confirm private-network speech service",
                    MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
                if (confirm != IDYES) {
                    SetFocus(GetDlgItem(dialog, IDC_SPEECH_SERVICE_BASE_URL));
                    return TRUE;
                }
            }

            if (proposed.enabled &&
                typedApiKey.empty() &&
                clearKey &&
                !isLocalOrPrivateHost(endpoint.host)) {
                showValidationError(
                    dialog,
                    IDC_SPEECH_SERVICE_API_KEY,
                    L"Removing this key would leave this public or unclassified service without authentication. "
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
                       !isLocalOrPrivateHost(endpoint.host)) {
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
                        : L"A public or unclassified speech service needs an API key. "
                          L"A loopback or private LAN/VPN service can run without one.";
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
