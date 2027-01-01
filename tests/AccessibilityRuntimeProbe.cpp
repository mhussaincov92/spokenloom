#include <windows.h>
#include <commctrl.h>
#include <oleacc.h>
#include <objbase.h>
#include <uiautomation.h>

#include <atomic>
#include <iostream>
#include <string>

#include "app/LiveRegionAnnouncer.h"
#include "app/resource.h"

namespace {

std::atomic<bool> g_liveRegionEventReceived{false};
std::atomic<bool> g_msaaFallbackEventReceived{false};
HWND g_expectedStatusControl = nullptr;

void CALLBACK winEventCallback(
    HWINEVENTHOOK,
    DWORD event,
    HWND window,
    LONG objectId,
    LONG childId,
    DWORD,
    DWORD) {
    if (window != g_expectedStatusControl ||
        objectId != OBJID_CLIENT ||
        childId != CHILDID_SELF) {
        return;
    }
    if (event == EVENT_OBJECT_LIVEREGIONCHANGED) {
        g_liveRegionEventReceived.store(true);
    } else if (event == EVENT_OBJECT_NAMECHANGE) {
        g_msaaFallbackEventReceived.store(true);
    }
}

bool check(bool passed, const char* message) {
    if (!passed) {
        std::cerr << "FAIL: " << message << "\n";
        return false;
    }
    std::cout << "PASS: " << message << "\n";
    return true;
}

INT_PTR CALLBACK mainDialogTemplateProcedure(
    HWND,
    UINT message,
    WPARAM,
    LPARAM) {
    return message == WM_INITDIALOG ? TRUE : FALSE;
}

bool inspectMainDialogControl(
    IUIAutomation* automation,
    HWND dialog,
    int controlId,
    const wchar_t* expectedName,
    CONTROLTYPEID expectedControlType,
    BOOL expectedKeyboardFocusable,
    const char* description) {

    HWND control = GetDlgItem(dialog, controlId);
    if (control == nullptr) {
        return check(false, description);
    }

    IUIAutomationElement* element = nullptr;
    HRESULT result = automation->ElementFromHandle(control, &element);
    BSTR name = nullptr;
    CONTROLTYPEID controlType = 0;
    BOOL keyboardFocusable = FALSE;
    if (SUCCEEDED(result) && element != nullptr) {
        result = element->get_CurrentName(&name);
    }
    if (SUCCEEDED(result) && element != nullptr) {
        result = element->get_CurrentControlType(&controlType);
    }
    if (SUCCEEDED(result) && element != nullptr) {
        result = element->get_CurrentIsKeyboardFocusable(&keyboardFocusable);
    }

    const std::wstring actualName =
        name == nullptr ? std::wstring{} :
        std::wstring(name, SysStringLen(name));
    const bool matches = SUCCEEDED(result) &&
        actualName == expectedName &&
        controlType == expectedControlType &&
        keyboardFocusable == expectedKeyboardFocusable;

    if (!matches) {
        std::wcerr << L"  Actual UIA name: [" << actualName
                   << L"], control type: " << controlType
                   << L", keyboard focusable: "
                   << (keyboardFocusable ? L"yes" : L"no")
                   << L", HRESULT: 0x" << std::hex
                   << static_cast<unsigned long>(result)
                   << std::dec << L"\n";
    }

    if (name != nullptr) SysFreeString(name);
    if (element != nullptr) element->Release();
    return check(matches, description);
}

bool runMainDialogTemplateAccessibilityTest() {
    HWND host = CreateWindowExW(
        0,
        L"STATIC",
        L"Spokenloom main-dialog accessibility probe",
        WS_OVERLAPPED,
        0, 0, 560, 420,
        nullptr,
        nullptr,
        GetModuleHandleW(nullptr),
        nullptr);
    if (host == nullptr) {
        return check(false, "Create the host window for the real main dialog template.");
    }

    HWND dialog = CreateDialogParamW(
        GetModuleHandleW(nullptr),
        MAKEINTRESOURCEW(IDD_MAIN_CONTENT),
        host,
        mainDialogTemplateProcedure,
        0);
    if (dialog == nullptr) {
        DestroyWindow(host);
        return check(false, "Create the real Spokenloom main dialog resource.");
    }

    ShowWindow(host, SW_SHOWNOACTIVATE);
    ShowWindow(dialog, SW_SHOW);
    UpdateWindow(host);
    UpdateWindow(dialog);

    IUIAutomation* automation = nullptr;
    HRESULT result = CoCreateInstance(
        CLSID_CUIAutomation,
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&automation));
    if (FAILED(result) || automation == nullptr) {
        DestroyWindow(dialog);
        DestroyWindow(host);
        return check(false, "Create UI Automation for the real main dialog resource.");
    }

    bool passed = true;
    passed = inspectMainDialogControl(
        automation, dialog, IDC_SPEECH_VOICE_COMBO,
        L"Speech voice:", UIA_ComboBoxControlTypeId, TRUE,
        "Real main dialog: Speech voice selector has its label, combo-box role and keyboard focus.") && passed;
    passed = inspectMainDialogControl(
        automation, dialog, IDC_TEXT_EDIT,
        L"Text to read:", UIA_EditControlTypeId, TRUE,
        "Real main dialog: text editor has its label, edit role and keyboard focus.") && passed;
    passed = inspectMainDialogControl(
        automation, dialog, IDC_CREATE_MP3,
        L"Create audio...", UIA_ButtonControlTypeId, TRUE,
        "Real main dialog: Create audio button has its name, button role and keyboard focus.") && passed;
    passed = inspectMainDialogControl(
        automation, dialog, IDC_CANCEL_CONVERSION,
        L"Cancel conversion", UIA_ButtonControlTypeId, TRUE,
        "Real main dialog: Cancel conversion has its name, button role and keyboard focus.") && passed;
    passed = inspectMainDialogControl(
        automation, dialog, IDC_PROGRESS_LABEL,
        L"Conversion progress:", UIA_TextControlTypeId, FALSE,
        "Real main dialog: progress label is exposed as readable text.") && passed;
    passed = inspectMainDialogControl(
        automation, dialog, IDC_PROGRESS_PERCENT,
        L"0% complete", UIA_TextControlTypeId, FALSE,
        "Real main dialog: percentage text exposes its initial value.") && passed;

    // Changing the percentage must not replace the progress bar's own name.
    SetWindowTextW(
        GetDlgItem(dialog, IDC_PROGRESS_PERCENT),
        L"75% complete");
    passed = inspectMainDialogControl(
        automation, dialog, IDC_CONVERSION_PROGRESS,
        L"Conversion progress:", UIA_ProgressBarControlTypeId, TRUE,
        "Real main dialog: progress bar keeps its Conversion progress name as the percentage changes.") && passed;
    SetWindowTextW(
        GetDlgItem(dialog, IDC_PROGRESS_PERCENT),
        L"0% complete");

    passed = inspectMainDialogControl(
        automation, dialog, IDC_STATUS_TEXT,
        L"Discovering installed speech voices...", UIA_TextControlTypeId, FALSE,
        "Real main dialog: status text is exposed to UI Automation.") && passed;

    const HWND voice = GetDlgItem(dialog, IDC_SPEECH_VOICE_COMBO);
    const HWND editor = GetDlgItem(dialog, IDC_TEXT_EDIT);
    const HWND create = GetDlgItem(dialog, IDC_CREATE_MP3);
    const HWND cancel = GetDlgItem(dialog, IDC_CANCEL_CONVERSION);
    const bool visibleEditorTabOrder =
        GetNextDlgTabItem(dialog, voice, FALSE) == editor &&
        GetNextDlgTabItem(dialog, editor, FALSE) == create &&
        GetNextDlgTabItem(dialog, create, FALSE) == cancel &&
        GetNextDlgTabItem(dialog, cancel, FALSE) == voice;
    passed = check(
        visibleEditorTabOrder,
        "Real main dialog: Tab order is voice, text editor, Create audio, Cancel, then voice.") && passed;

    ShowWindow(editor, SW_HIDE);
    const HWND nextAfterVoiceWhenEditorHidden =
        GetNextDlgTabItem(dialog, voice, FALSE);
    ShowWindow(editor, SW_SHOW);
    const bool hiddenEditorSkipped =
        nextAfterVoiceWhenEditorHidden == create;
    passed = check(
        hiddenEditorSkipped,
        "Real main dialog: a hidden text editor is skipped by keyboard Tab navigation.") && passed;

    automation->Release();
    DestroyWindow(dialog);
    DestroyWindow(host);
    return passed;
}

bool inspectPasswordEdit(
    IUIAutomation* automation,
    HWND dialog,
    int controlId,
    const wchar_t* expectedName,
    const char* description) {

    HWND control = GetDlgItem(dialog, controlId);
    if (control == nullptr) {
        return check(false, description);
    }

    IUIAutomationElement* element = nullptr;
    HRESULT result = automation->ElementFromHandle(control, &element);
    BSTR name = nullptr;
    CONTROLTYPEID controlType = 0;
    BOOL keyboardFocusable = FALSE;
    BOOL isPassword = FALSE;
    if (SUCCEEDED(result) && element != nullptr) result = element->get_CurrentName(&name);
    if (SUCCEEDED(result) && element != nullptr) result = element->get_CurrentControlType(&controlType);
    if (SUCCEEDED(result) && element != nullptr) result = element->get_CurrentIsKeyboardFocusable(&keyboardFocusable);
    if (SUCCEEDED(result) && element != nullptr) result = element->get_CurrentIsPassword(&isPassword);

    const std::wstring actualName =
        name == nullptr ? std::wstring{} :
        std::wstring(name, SysStringLen(name));
    const bool nativePasswordStyle =
        (GetWindowLongPtrW(control, GWL_STYLE) & ES_PASSWORD) != 0;
    const bool matches = SUCCEEDED(result) &&
        actualName == expectedName &&
        controlType == UIA_EditControlTypeId &&
        keyboardFocusable &&
        isPassword &&
        nativePasswordStyle;

    if (!matches) {
        std::wcerr << L"  API-key UIA name: [" << actualName
                   << L"], control type: " << controlType
                   << L", focusable: " << (keyboardFocusable ? L"yes" : L"no")
                   << L", UIA password: " << (isPassword ? L"yes" : L"no")
                   << L", native ES_PASSWORD: "
                   << (nativePasswordStyle ? L"yes" : L"no")
                   << L", HRESULT: 0x" << std::hex
                   << static_cast<unsigned long>(result) << std::dec << L"\n";
    }

    if (name != nullptr) SysFreeString(name);
    if (element != nullptr) element->Release();
    return check(matches, description);
}

bool checkDialogTabOrder(
    HWND dialog,
    const int* controlIds,
    std::size_t count,
    const char* description) {
    if (controlIds == nullptr || count < 2U) {
        return check(false, description);
    }

    bool matches = true;
    for (std::size_t index = 0; index < count; ++index) {
        const HWND current = GetDlgItem(dialog, controlIds[index]);
        const HWND expectedNext = GetDlgItem(
            dialog, controlIds[(index + 1U) % count]);
        const HWND actualNext = current == nullptr
            ? nullptr
            : GetNextDlgTabItem(dialog, current, FALSE);
        if (current == nullptr || expectedNext == nullptr ||
            actualNext != expectedNext) {
            std::cerr << "  Tab order mismatch: current control "
                      << controlIds[index] << ", expected next control "
                      << controlIds[(index + 1U) % count] << ", actual next control "
                      << (actualNext == nullptr ? -1 : GetDlgCtrlID(actualNext))
                      << "\n";
            matches = false;
            break;
        }
    }
    return check(matches, description);
}

bool runOptionsDialogTemplateAccessibilityTest() {
    HWND owner = CreateWindowExW(
        0, L"STATIC", L"Spokenloom Options dialog probe",
        WS_OVERLAPPED, 0, 0, 460, 430,
        nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (owner == nullptr) {
        return check(false, "Create the Options dialog test owner.");
    }

    HWND dialog = CreateDialogParamW(
        GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_OPTIONS),
        owner, mainDialogTemplateProcedure, 0);
    if (dialog == nullptr) {
        DestroyWindow(owner);
        return check(false, "Create the real Spokenloom Options dialog resource.");
    }

    ShowWindow(owner, SW_SHOWNOACTIVATE);
    ShowWindow(dialog, SW_SHOW);
    UpdateWindow(dialog);

    IUIAutomation* automation = nullptr;
    HRESULT result = CoCreateInstance(
        CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&automation));
    if (FAILED(result) || automation == nullptr) {
        DestroyWindow(dialog);
        DestroyWindow(owner);
        return check(false, "Create UI Automation for the real Options dialog.");
    }

    bool passed = true;
    passed = inspectMainDialogControl(
        automation, dialog, IDC_OUTPUT_FORMAT,
        L"Output format:", UIA_ComboBoxControlTypeId, TRUE,
        "Options dialog: Output format is named and exposed as a keyboard-focusable combo box.") && passed;
    passed = inspectMainDialogControl(
        automation, dialog, IDC_OUTPUT_CHANNELS,
        L"Output channels:", UIA_ComboBoxControlTypeId, TRUE,
        "Options dialog: Output channels is named and exposed as a keyboard-focusable combo box.") && passed;
    passed = inspectMainDialogControl(
        automation, dialog, IDC_OUTPUT_SAMPLE_RATE,
        L"Output sample rate (Hz):", UIA_EditControlTypeId, TRUE,
        "Options dialog: sample-rate field has its label and edit role.") && passed;
    passed = inspectMainDialogControl(
        automation, dialog, IDC_OUTPUT_BITRATE,
        L"Target bitrate (bps):", UIA_EditControlTypeId, TRUE,
        "Options dialog: bitrate field has its label and edit role.") && passed;
    passed = inspectMainDialogControl(
        automation, dialog, IDC_SAPI_RATE_SLIDER,
        L"SAPI speaking rate:", UIA_SliderControlTypeId, TRUE,
        "Options dialog: SAPI speaking-rate trackbar has a name and slider role.") && passed;
    passed = inspectMainDialogControl(
        automation, dialog, IDC_DEFAULT_OUTPUT_DIRECTORY,
        L"Default output folder:", UIA_EditControlTypeId, TRUE,
        "Options dialog: default output folder has its label and edit role.") && passed;
    passed = inspectMainDialogControl(
        automation, dialog, IDC_BROWSE_OUTPUT_DIRECTORY,
        L"Browse...", UIA_ButtonControlTypeId, TRUE,
        "Options dialog: Browse output folder is a named button.") && passed;
    passed = inspectMainDialogControl(
        automation, dialog, IDC_SHOW_TEXT_EDITOR,
        L"Show the editable text area on the main window",
        UIA_CheckBoxControlTypeId, TRUE,
        "Options dialog: Show editable text area is an accessible checkbox.") && passed;
    passed = inspectMainDialogControl(
        automation, dialog, IDOK,
        L"OK", UIA_ButtonControlTypeId, TRUE,
        "Options dialog: OK is an accessible button.") && passed;
    passed = inspectMainDialogControl(
        automation, dialog, IDCANCEL,
        L"Cancel", UIA_ButtonControlTypeId, TRUE,
        "Options dialog: Cancel is an accessible button.") && passed;

    const int tabOrder[] = {
        IDC_OUTPUT_FORMAT, IDC_OUTPUT_CHANNELS,
        IDC_OUTPUT_SAMPLE_RATE, IDC_OUTPUT_BITRATE,
        IDC_SAPI_RATE_SLIDER, IDC_DEFAULT_OUTPUT_DIRECTORY,
        IDC_BROWSE_OUTPUT_DIRECTORY, IDC_SHOW_TEXT_EDITOR,
        IDOK, IDCANCEL
    };
    passed = checkDialogTabOrder(
        dialog, tabOrder, (sizeof(tabOrder) / sizeof(tabOrder[0])),
        "Options dialog: Tab moves through format, channels, rate, bitrate, SAPI speed, folder, Browse, editor checkbox, OK and Cancel.") && passed;

    automation->Release();
    DestroyWindow(dialog);
    DestroyWindow(owner);
    return passed;
}

bool runSpeechServiceDialogTemplateAccessibilityTest() {
    HWND owner = CreateWindowExW(
        0, L"STATIC", L"Spokenloom Speech Service dialog probe",
        WS_OVERLAPPED, 0, 0, 560, 520,
        nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (owner == nullptr) {
        return check(false, "Create the Speech Service dialog test owner.");
    }

    HWND dialog = CreateDialogParamW(
        GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_SPEECH_SERVICE),
        owner, mainDialogTemplateProcedure, 0);
    if (dialog == nullptr) {
        DestroyWindow(owner);
        return check(false, "Create the real Spokenloom Speech Service dialog resource.");
    }

    ShowWindow(owner, SW_SHOWNOACTIVATE);
    ShowWindow(dialog, SW_SHOW);
    UpdateWindow(dialog);

    IUIAutomation* automation = nullptr;
    HRESULT result = CoCreateInstance(
        CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&automation));
    if (FAILED(result) || automation == nullptr) {
        DestroyWindow(dialog);
        DestroyWindow(owner);
        return check(false, "Create UI Automation for the Speech Service dialog.");
    }

    bool passed = true;
    passed = inspectMainDialogControl(
        automation, dialog, IDC_SPEECH_SERVICE_ENABLED,
        L"Enable this speech provider", UIA_CheckBoxControlTypeId, TRUE,
        "Speech Service dialog: provider enable switch is an accessible checkbox.") && passed;
    passed = inspectMainDialogControl(
        automation, dialog, IDC_SPEECH_SERVICE_BASE_URL,
        L"Base URL:", UIA_EditControlTypeId, TRUE,
        "Speech Service dialog: Base URL has its label and edit role.") && passed;
    passed = inspectMainDialogControl(
        automation, dialog, IDC_SPEECH_SERVICE_CHECK,
        L"Check service / load models", UIA_ButtonControlTypeId, TRUE,
        "Speech Service dialog: Check service / load models is a named button.") && passed;
    passed = inspectMainDialogControl(
        automation, dialog, IDC_SPEECH_SERVICE_SCAN_LOCAL,
        L"Scan local network", UIA_ButtonControlTypeId, TRUE,
        "Speech Service dialog: local-network scan is a named, keyboard-focusable button.") && passed;
    passed = inspectMainDialogControl(
        automation, dialog, IDC_SPEECH_SERVICE_LOCAL_SERVERS,
        L"Discovered local Ollama servers:", UIA_ComboBoxControlTypeId, TRUE,
        "Speech Service dialog: discovered local Ollama servers has a label and combo-box role.") && passed;
    passed = inspectMainDialogControl(
        automation, dialog, IDC_SPEECH_SERVICE_MODEL,
        L"Model:", UIA_ComboBoxControlTypeId, TRUE,
        "Speech Service dialog: Model field has its label and combo-box role.") && passed;
    passed = inspectMainDialogControl(
        automation, dialog, IDC_SPEECH_SERVICE_VOICE,
        L"Voice:", UIA_ComboBoxControlTypeId, TRUE,
        "Speech Service dialog: Voice field has its label and combo-box role.") && passed;
    passed = inspectMainDialogControl(
        automation, dialog, IDC_SPEECH_SERVICE_INSTRUCTIONS,
        L"Instructions:", UIA_EditControlTypeId, TRUE,
        "Speech Service dialog: Instructions is a named edit control.") && passed;
    passed = inspectMainDialogControl(
        automation, dialog, IDC_SPEECH_SERVICE_SEND_SPEED,
        L"Send optional speed parameter", UIA_CheckBoxControlTypeId, TRUE,
        "Speech Service dialog: Send optional speed parameter is an accessible checkbox.") && passed;
    passed = inspectMainDialogControl(
        automation, dialog, IDC_SPEECH_SERVICE_SPEED,
        L"Speed (0.25 to 4.0):", UIA_EditControlTypeId, TRUE,
        "Speech Service dialog: speed value field has its label and edit role.") && passed;
    passed = inspectPasswordEdit(
        automation, dialog, IDC_SPEECH_SERVICE_API_KEY,
        L"API key:",
        "Speech Service dialog: API key is keyboard accessible and identified as a password by UIA and ES_PASSWORD.") && passed;
    passed = inspectMainDialogControl(
        automation, dialog, IDC_SPEECH_SERVICE_CLEAR_KEY,
        L"Remove the saved key for this endpoint",
        UIA_CheckBoxControlTypeId, TRUE,
        "Speech Service dialog: Remove saved key is an accessible checkbox.") && passed;
    passed = inspectMainDialogControl(
        automation, dialog, IDC_SPEECH_SERVICE_DISCOVERY_STATUS,
        L"Service status: model discovery and speech capability results appear here.",
        UIA_TextControlTypeId, FALSE,
        "Speech Service dialog: service discovery status is readable UIA text.") && passed;
    passed = inspectMainDialogControl(
        automation, dialog, IDOK,
        L"Save", UIA_ButtonControlTypeId, TRUE,
        "Speech Service dialog: Save is an accessible button.") && passed;
    passed = inspectMainDialogControl(
        automation, dialog, IDCANCEL,
        L"Cancel", UIA_ButtonControlTypeId, TRUE,
        "Speech Service dialog: Cancel is an accessible button.") && passed;

    const int tabOrder[] = {
        IDC_SPEECH_SERVICE_ENABLED, IDC_SPEECH_SERVICE_BASE_URL,
        IDC_SPEECH_SERVICE_CHECK, IDC_SPEECH_SERVICE_SCAN_LOCAL,
        IDC_SPEECH_SERVICE_LOCAL_SERVERS, IDC_SPEECH_SERVICE_MODEL,
        IDC_SPEECH_SERVICE_VOICE, IDC_SPEECH_SERVICE_INSTRUCTIONS,
        IDC_SPEECH_SERVICE_SEND_SPEED, IDC_SPEECH_SERVICE_SPEED,
        IDC_SPEECH_SERVICE_API_KEY, IDC_SPEECH_SERVICE_CLEAR_KEY,
        IDOK, IDCANCEL
    };
    passed = checkDialogTabOrder(
        dialog, tabOrder, (sizeof(tabOrder) / sizeof(tabOrder[0])),
        "Speech Service dialog: Tab moves through provider, URL, check, local scan, discovered servers, model, voice, instructions, speed, key, remove-key, Save and Cancel.") && passed;

    automation->Release();
    DestroyWindow(dialog);
    DestroyWindow(owner);
    return passed;
}

HRESULT rejectPropertyServices(
    IAccPropServices** services) noexcept {
    if (services != nullptr) {
        *services = nullptr;
    }
    // Model the exact activation failure that must trigger the MSAA fallback.
    return CO_E_NOTINITIALIZED;
}

DWORD WINAPI runMsaaFallbackWorker(void*) {
    HWND parent = CreateWindowExW(
        0,
        L"STATIC",
        L"Spokenloom MSAA fallback probe",
        WS_OVERLAPPED,
        0, 0, 320, 100,
        nullptr,
        nullptr,
        GetModuleHandleW(nullptr),
        nullptr);
    if (parent == nullptr) {
        std::cerr << "FAIL: create MSAA fallback parent window.\n";
        return 1;
    }

    HWND status = CreateWindowExW(
        0,
        L"STATIC",
        L"Ready",
        WS_CHILD | WS_VISIBLE,
        8, 8, 280, 28,
        parent,
        nullptr,
        GetModuleHandleW(nullptr),
        nullptr);
    if (status == nullptr) {
        DestroyWindow(parent);
        std::cerr << "FAIL: create MSAA fallback status control.\n";
        return 1;
    }

    ShowWindow(parent, SW_SHOWNOACTIVATE);
    UpdateWindow(parent);
    UpdateWindow(status);

    g_expectedStatusControl = status;
    g_msaaFallbackEventReceived.store(false);
    HWINEVENTHOOK fallbackHook = SetWinEventHook(
        EVENT_OBJECT_NAMECHANGE,
        EVENT_OBJECT_NAMECHANGE,
        nullptr,
        winEventCallback,
        GetCurrentProcessId(),
        GetCurrentThreadId(),
        WINEVENT_OUTOFCONTEXT);

    // Force property-service activation to fail, independent of the runner's
    // COM apartment setup. attach() must retain the HWND for announce().
    spokenloom::app::LiveRegionAnnouncer fallbackAnnouncer(
        &rejectPropertyServices);
    const bool fallbackAttached = fallbackAnnouncer.attach(status);
    SetWindowTextW(status, L"Generating audio: 75 percent complete.");
    fallbackAnnouncer.announce();

    if (fallbackHook != nullptr) {
        const ULONGLONG deadline = GetTickCount64() + 1000U;
        while (!g_msaaFallbackEventReceived.load() &&
               GetTickCount64() < deadline) {
            MSG message{};
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
            Sleep(10);
        }
        UnhookWinEvent(fallbackHook);
    }

    const bool fallbackEventReceived =
        fallbackHook != nullptr && g_msaaFallbackEventReceived.load();
    fallbackAnnouncer.detach();
    DestroyWindow(parent);

    bool passed = true;
    passed = check(
        !fallbackAttached && !fallbackAnnouncer.enabled(),
        "Live-region activation failure leaves the fallback announcer available.") && passed;
    passed = check(
        fallbackEventReceived,
        "MSAA name-change fallback raises EVENT_OBJECT_NAMECHANGE.") && passed;
    return passed ? 0U : 1U;
}

bool runMsaaFallbackTestThread() {
    HANDLE worker = CreateThread(
        nullptr,
        0,
        runMsaaFallbackWorker,
        nullptr,
        0,
        nullptr);
    if (worker == nullptr) {
        return check(false, "Create a worker thread for the MSAA fallback test.");
    }

    const DWORD waitResult = WaitForSingleObject(worker, 10'000U);
    DWORD exitCode = 1U;
    const bool readExitCode =
        waitResult == WAIT_OBJECT_0 &&
        GetExitCodeThread(worker, &exitCode) != FALSE;
    CloseHandle(worker);

    return check(
        readExitCode && exitCode == 0U,
        "The deterministic MSAA fallback test completes successfully.");
}

} // namespace

int main() {
    const HRESULT comResult = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(comResult) && comResult != RPC_E_CHANGED_MODE) {
        std::cerr << "FAIL: COM initialisation for accessibility test.\n";
        return 1;
    }
    const bool ownsComApartment = SUCCEEDED(comResult);

    const wchar_t* className = L"SpokenloomLiveRegionProbeWindow";
    WNDCLASSW windowClass{};
    windowClass.lpfnWndProc = DefWindowProcW;
    windowClass.hInstance = GetModuleHandleW(nullptr);
    windowClass.lpszClassName = className;
    RegisterClassW(&windowClass);

    HWND parent = CreateWindowExW(
        0,
        className,
        L"Spokenloom accessibility probe",
        WS_OVERLAPPED,
        0, 0, 300, 120,
        nullptr,
        nullptr,
        GetModuleHandleW(nullptr),
        nullptr);
    if (parent == nullptr) {
        if (ownsComApartment) CoUninitialize();
        std::cerr << "FAIL: create test parent window.\n";
        return 1;
    }

    INITCOMMONCONTROLSEX commonControls{};
    commonControls.dwSize = sizeof(commonControls);
    commonControls.dwICC = ICC_PROGRESS_CLASS | ICC_BAR_CLASSES;
    InitCommonControlsEx(&commonControls);
    ShowWindow(parent, SW_SHOWNOACTIVATE);
    UpdateWindow(parent);

    HWND status = CreateWindowExW(
        0,
        L"STATIC",
        L"Ready",
        WS_CHILD | WS_VISIBLE,
        8, 8, 260, 28,
        parent,
        nullptr,
        GetModuleHandleW(nullptr),
        nullptr);
    if (status == nullptr) {
        DestroyWindow(parent);
        if (ownsComApartment) CoUninitialize();
        std::cerr << "FAIL: create test status control.\n";
        return 1;
    }

    HWND progress = CreateWindowExW(
        0,
        PROGRESS_CLASSW,
        nullptr,
        WS_CHILD | WS_VISIBLE | PBS_SMOOTH,
        8, 42, 260, 32,
        parent,
        nullptr,
        GetModuleHandleW(nullptr),
        nullptr);
    HWND percentage = CreateWindowExW(
        0,
        L"STATIC",
        L"45% complete",
        WS_CHILD | WS_VISIBLE | SS_RIGHT,
        8, 78, 260, 22,
        parent,
        nullptr,
        GetModuleHandleW(nullptr),
        nullptr);
    HWND cancel = CreateWindowExW(
        0,
        L"BUTTON",
        L"Cancel conversion",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        8, 102, 160, 24,
        parent,
        nullptr,
        GetModuleHandleW(nullptr),
        nullptr);
    if (progress == nullptr || percentage == nullptr || cancel == nullptr) {
        DestroyWindow(parent);
        if (ownsComApartment) CoUninitialize();
        std::cerr << "FAIL: create progress, percentage or Cancel control.\\n";
        return 1;
    }
    SendMessageW(progress, PBM_SETRANGE32, 0, 100);
    SendMessageW(progress, PBM_SETPOS, 45, 0);
    EnableWindow(cancel, TRUE);
    UpdateWindow(progress);
    UpdateWindow(percentage);
    UpdateWindow(cancel);

    bool passed = true;
    passed = runMainDialogTemplateAccessibilityTest() && passed;
    passed = runOptionsDialogTemplateAccessibilityTest() && passed;
    passed = runSpeechServiceDialogTemplateAccessibilityTest() && passed;
    spokenloom::app::LiveRegionAnnouncer announcer;
    passed = check(
        announcer.attach(status) && announcer.enabled(),
        "Status control is registered as an accessible live region.") && passed;

    IUIAutomation* automation = nullptr;
    HRESULT result = CoCreateInstance(
        CLSID_CUIAutomation,
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&automation));
    if (FAILED(result) || automation == nullptr) {
        passed = check(false, "Create UI Automation client for live-region property check.") && passed;
    } else {
        IUIAutomationElement* element = nullptr;
        result = automation->ElementFromHandle(status, &element);
        IUIAutomationElement2* element2 = nullptr;
        if (SUCCEEDED(result) && element != nullptr) {
            result = element->QueryInterface(IID_PPV_ARGS(&element2));
        }

        LiveSetting setting = Off;
        if (SUCCEEDED(result) && element2 != nullptr) {
            result = element2->get_CurrentLiveSetting(&setting);
        }
        passed = check(
            SUCCEEDED(result) && setting == Polite,
            "UI Automation exposes the status label as a polite live region.") && passed;

        if (element2 != nullptr) element2->Release();
        if (element != nullptr) element->Release();
        IUIAutomationElement* progressElement = nullptr;
        HRESULT progressResult = automation->ElementFromHandle(
            progress, &progressElement);
        IUIAutomationRangeValuePattern* rangeValue = nullptr;
        if (SUCCEEDED(progressResult) && progressElement != nullptr) {
            progressResult = progressElement->GetCurrentPatternAs(
                UIA_RangeValuePatternId,
                IID_PPV_ARGS(&rangeValue));
        }
        double progressValue = -1.0;
        double progressMinimum = -1.0;
        double progressMaximum = -1.0;
        if (SUCCEEDED(progressResult) && rangeValue != nullptr) {
            progressResult = rangeValue->get_CurrentValue(&progressValue);
            if (SUCCEEDED(progressResult)) {
                progressResult = rangeValue->get_CurrentMinimum(&progressMinimum);
            }
            if (SUCCEEDED(progressResult)) {
                progressResult = rangeValue->get_CurrentMaximum(&progressMaximum);
            }
        }
        passed = check(
            SUCCEEDED(progressResult) &&
                progressValue == 45.0 &&
                progressMinimum == 0.0 &&
                progressMaximum == 100.0,
            "The progress bar exposes its 0 to 100 value to UI Automation.") && passed;
        if (rangeValue != nullptr) rangeValue->Release();
        if (progressElement != nullptr) progressElement->Release();

        IUIAutomationElement* percentElement = nullptr;
        HRESULT percentResult = automation->ElementFromHandle(
            percentage, &percentElement);
        BSTR percentName = nullptr;
        if (SUCCEEDED(percentResult) && percentElement != nullptr) {
            percentResult = percentElement->get_CurrentName(&percentName);
        }
        const bool percentageIsAccessible =
            SUCCEEDED(percentResult) && percentName != nullptr &&
            std::wstring(percentName) == L"45% complete";
        passed = check(
            percentageIsAccessible,
            "The percentage label exposes its current value as accessible text.") && passed;
        if (percentName != nullptr) SysFreeString(percentName);
        if (percentElement != nullptr) percentElement->Release();

        IUIAutomationElement* cancelElement = nullptr;
        HRESULT cancelResult = automation->ElementFromHandle(
            cancel, &cancelElement);
        BOOL cancelEnabled = FALSE;
        if (SUCCEEDED(cancelResult) && cancelElement != nullptr) {
            cancelResult = cancelElement->get_CurrentIsEnabled(&cancelEnabled);
        }
        passed = check(
            SUCCEEDED(cancelResult) && cancelEnabled == TRUE,
            "The Cancel conversion control is enabled during a job.") && passed;
        if (cancelElement != nullptr) cancelElement->Release();

        automation->Release();
    }

    SetWindowTextW(status, L"Generating audio: 50 percent complete.");
    g_expectedStatusControl = status;
    g_liveRegionEventReceived.store(false);
    HWINEVENTHOOK hook = SetWinEventHook(
        EVENT_OBJECT_LIVEREGIONCHANGED,
        EVENT_OBJECT_LIVEREGIONCHANGED,
        nullptr,
        winEventCallback,
        GetCurrentProcessId(),
        GetCurrentThreadId(),
        WINEVENT_OUTOFCONTEXT);
    announcer.announce();
    if (hook != nullptr) {
        // Give the out-of-context WinEvent hook time to deliver its callback.
        const ULONGLONG deadline = GetTickCount64() + 1000U;
        while (!g_liveRegionEventReceived.load() &&
               GetTickCount64() < deadline) {
            MSG message{};
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
            Sleep(10);
        }
        UnhookWinEvent(hook);
    }
    passed = check(
        hook != nullptr && g_liveRegionEventReceived.load(),
        "A status update raises EVENT_OBJECT_LIVEREGIONCHANGED.") && passed;

    announcer.detach();
    passed = check(
        !announcer.enabled(),
        "The live-region accessibility property is released on detach.") && passed;

    passed = runMsaaFallbackTestThread() && passed;

    DestroyWindow(parent);
    if (ownsComApartment) CoUninitialize();

    if (!passed) return 1;
    std::cout << "PASS: accessibility live-region tests succeeded.\n";
    return 0;
}
