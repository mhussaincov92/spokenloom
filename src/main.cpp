#include <windows.h>

#include <iterator>
#include <string>

#include "app/OptionsDialog.h"
#include "app/resource.h"
#include "audio/EncoderSettings.h"

namespace {

constexpr wchar_t kWindowClassName[] = L"SpokenloomMainWindow";
constexpr wchar_t kWindowTitle[] = L"Spokenloom - Audiobook Creator";

HINSTANCE g_instance = nullptr;
HWND g_statusText = nullptr;
spokenloom::audio::EncoderSettings g_settings{};

std::wstring channelName(spokenloom::audio::ChannelLayout channels) {
    return channels == spokenloom::audio::ChannelLayout::Stereo
        ? L"Stereo"
        : L"Mono";
}

void updateStatusText() {
    if (g_statusText == nullptr) {
        return;
    }

    const std::wstring message =
        L"Session output preferences: " +
        channelName(g_settings.outputChannels) +
        L", " +
        std::to_wstring(g_settings.outputSampleRateHz) +
        L" Hz. Audio conversion is not implemented yet.";

    SetWindowTextW(g_statusText, message.c_str());
}

HMENU createApplicationMenu() {
    HMENU mainMenu = CreateMenu();
    HMENU fileMenu = CreatePopupMenu();

    if (mainMenu == nullptr || fileMenu == nullptr) {
        if (mainMenu != nullptr) {
            DestroyMenu(mainMenu);
        }
        if (fileMenu != nullptr) {
            DestroyMenu(fileMenu);
        }
        return nullptr;
    }

    AppendMenuW(fileMenu, MF_STRING, IDM_FILE_OPTIONS, L"&Options...");
    AppendMenuW(fileMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(fileMenu, MF_STRING, IDM_FILE_EXIT, L"E&xit");
    AppendMenuW(mainMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(fileMenu), L"&File");

    return mainMenu;
}

LRESULT CALLBACK mainWindowProcedure(
    HWND window,
    UINT message,
    WPARAM wParam,
    LPARAM lParam) {

    switch (message) {
    case WM_CREATE:
        g_statusText = CreateWindowExW(
            0,
            L"STATIC",
            L"Spokenloom foundation prototype. MP3 is the first encoder target.",
            WS_CHILD | WS_VISIBLE | SS_LEFT,
            16,
            20,
            620,
            44,
            window,
            nullptr,
            g_instance,
            nullptr);

        if (g_statusText == nullptr) {
            return -1;
        }

        updateStatusText();
        return 0;

    case WM_SIZE:
        if (g_statusText != nullptr) {
            const int width = LOWORD(lParam);
            MoveWindow(g_statusText, 16, 20, width > 32 ? width - 32 : 1, 44, TRUE);
        }
        return 0;

    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDM_FILE_OPTIONS:
            if (spokenloom::app::showOptionsDialog(
                    g_instance,
                    window,
                    g_settings) == IDOK) {
                updateStatusText();
            }
            return 0;

        case IDM_FILE_EXIT:
            DestroyWindow(window);
            return 0;

        default:
            break;
        }
        break;

    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;

    default:
        break;
    }

    return DefWindowProcW(window, message, wParam, lParam);
}

} // namespace

int WINAPI wWinMain(
    HINSTANCE instance,
    HINSTANCE,
    PWSTR,
    int showCommand) {

    g_instance = instance;

    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = mainWindowProcedure;
    windowClass.hInstance = instance;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    windowClass.lpszClassName = kWindowClassName;

    if (RegisterClassExW(&windowClass) == 0) {
        MessageBoxW(
            nullptr,
            L"Spokenloom could not register its main window.",
            L"Spokenloom",
            MB_OK | MB_ICONERROR);
        return 1;
    }

    HWND window = CreateWindowExW(
        0,
        kWindowClassName,
        kWindowTitle,
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        700,
        360,
        nullptr,
        createApplicationMenu(),
        instance,
        nullptr);

    if (window == nullptr) {
        MessageBoxW(
            nullptr,
            L"Spokenloom could not create its main window.",
            L"Spokenloom",
            MB_OK | MB_ICONERROR);
        return 1;
    }

    ShowWindow(window, showCommand);
    UpdateWindow(window);

    ACCEL acceleratorEntries[] = {
        { static_cast<BYTE>(FVIRTKEY | FCONTROL), VK_OEM_COMMA, IDM_FILE_OPTIONS }
    };
    HACCEL accelerators = CreateAcceleratorTableW(
        acceleratorEntries,
        static_cast<int>(std::size(acceleratorEntries)));

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (accelerators == nullptr ||
            !TranslateAcceleratorW(window, accelerators, &message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }

    if (accelerators != nullptr) {
        DestroyAcceleratorTable(accelerators);
    }

    return static_cast<int>(message.wParam);
}
