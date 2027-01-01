#include <windows.h>
#include <commctrl.h>
#include <oleacc.h>
#include <objbase.h>
#include <uiautomation.h>

#include <atomic>
#include <iostream>

#include "app/LiveRegionAnnouncer.h"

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

DWORD WINAPI runMsaaFallbackWithoutComWorker(void*) {
    // This worker thread has never called CoInitializeEx. Prove that COM is
    // genuinely unavailable before exercising the fallback; do not rely on
    // balancing CoUninitialize calls on the UI Automation test thread.
    ULONG_PTR contextToken = 0;
    const HRESULT contextResult = CoGetContextToken(&contextToken);
    if (contextResult != CO_E_NOTINITIALIZED) {
        std::cerr << "FAIL: fallback worker unexpectedly has COM initialised.\\n";
        return 1;
    }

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
        std::cerr << "FAIL: create no-COM fallback parent window.\\n";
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
        std::cerr << "FAIL: create no-COM fallback status control.\\n";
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

    spokenloom::app::LiveRegionAnnouncer fallbackAnnouncer;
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
        !fallbackAttached,
        "UI Automation live-region setup reports failure when COM is unavailable.") && passed;
    passed = check(
        fallbackEventReceived,
        "MSAA name-change fallback announces the status control on a thread without COM.") && passed;
    return passed ? 0U : 1U;
}

bool runMsaaFallbackWithoutComThread() {
    HANDLE worker = CreateThread(
        nullptr,
        0,
        runMsaaFallbackWithoutComWorker,
        nullptr,
        0,
        nullptr);
    if (worker == nullptr) {
        return check(false, "Create an isolated no-COM worker thread for the MSAA fallback test.");
    }

    const DWORD waitResult = WaitForSingleObject(worker, 10'000U);
    DWORD exitCode = 1U;
    const bool readExitCode =
        waitResult == WAIT_OBJECT_0 &&
        GetExitCodeThread(worker, &exitCode) != FALSE;
    CloseHandle(worker);

    return check(
        readExitCode && exitCode == 0U,
        "The isolated no-COM MSAA fallback test completes successfully.");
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
    commonControls.dwICC = ICC_PROGRESS_CLASS;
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

    passed = runMsaaFallbackWithoutComThread() && passed;

    DestroyWindow(parent);
    if (ownsComApartment) CoUninitialize();

    if (!passed) return 1;
    std::cout << "PASS: accessibility live-region tests succeeded.\n";
    return 0;
}
