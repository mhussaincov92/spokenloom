#include <windows.h>
#include <oleacc.h>
#include <uiautomation.h>

#include <atomic>
#include <iostream>

#include "app/LiveRegionAnnouncer.h"

namespace {

std::atomic<bool> g_liveRegionEventReceived{false};
HWND g_expectedStatusControl = nullptr;

void CALLBACK winEventCallback(
    HWINEVENTHOOK,
    DWORD event,
    HWND window,
    LONG objectId,
    LONG childId,
    DWORD,
    DWORD) {
    if (event == EVENT_OBJECT_LIVEREGIONCHANGED &&
        window == g_expectedStatusControl &&
        objectId == OBJID_CLIENT &&
        childId == CHILDID_SELF) {
        g_liveRegionEventReceived.store(true);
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

    DestroyWindow(parent);
    if (ownsComApartment) CoUninitialize();

    if (!passed) return 1;
    std::cout << "PASS: accessibility live-region tests succeeded.\n";
    return 0;
}
