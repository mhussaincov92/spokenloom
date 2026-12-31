#include <windows.h>

#include <winrt/base.h>

#include <iterator>
#include <string>
#include <vector>

#include "app/OptionsDialog.h"
#include "app/resource.h"
#include "audio/EncoderSettings.h"
#include "speech/VoiceCatalog.h"

namespace {

constexpr wchar_t kWindowClassName[] = L"SpokenloomMainWindow";
constexpr wchar_t kWindowTitle[] = L"Spokenloom - Audiobook Creator";

HINSTANCE g_instance = nullptr;
HWND g_voiceCombo = nullptr;
HWND g_statusText = nullptr;
spokenloom::audio::EncoderSettings g_settings{};
std::vector<spokenloom::speech::SpeechVoiceInfo> g_voices;

std::wstring channelName(spokenloom::audio::ChannelLayout channels) {
    return channels == spokenloom::audio::ChannelLayout::Stereo
        ? L"Stereo"
        : L"Mono";
}

std::wstring voiceLabel(const spokenloom::speech::SpeechVoiceInfo& voice) {
    const wchar_t* provider =
        voice.engine == spokenloom::speech::SpeechEngineKind::Sapi5
            ? L"[SAPI 5] "
            : L"[OneCore] ";

    return std::wstring(provider) + voice.displayName;
}

void updateStatusText(
    std::size_t sapiCount,
    std::size_t oneCoreCount,
    const std::wstring& discoveryNote = {}) {

    if (g_statusText == nullptr) {
        return;
    }

    std::wstring message =
        L"Found " + std::to_wstring(sapiCount) + L" SAPI 5 voices and " +
        std::to_wstring(oneCoreCount) + L" OneCore voices. "
        L"Audio conversion is the next implementation step.";

    if (!discoveryNote.empty()) {
        message += L" ";
        message += discoveryNote;
    }

    SetWindowTextW(g_statusText, message.c_str());
}

void refreshVoices() {
    if (g_voiceCombo == nullptr) {
        return;
    }

    std::wstring sapiError;
    std::wstring oneCoreError;

    auto sapiVoices = spokenloom::speech::enumerateSapi5Voices(sapiError);
    auto oneCoreVoices = spokenloom::speech::enumerateOneCoreVoices(oneCoreError);

    g_voices.clear();
    g_voices.reserve(sapiVoices.size() + oneCoreVoices.size());

    for (auto& voice : sapiVoices) {
        g_voices.push_back(std::move(voice));
    }
    for (auto& voice : oneCoreVoices) {
        g_voices.push_back(std::move(voice));
    }

    SendMessageW(g_voiceCombo, CB_RESETCONTENT, 0, 0);

    int firstSapi = CB_ERR;
    int firstVoice = CB_ERR;
    std::size_t sapiCount = 0;
    std::size_t oneCoreCount = 0;

    for (std::size_t index = 0; index < g_voices.size(); ++index) {
        const auto& voice = g_voices[index];
        const std::wstring label = voiceLabel(voice);

        const LRESULT item = SendMessageW(
            g_voiceCombo,
            CB_ADDSTRING,
            0,
            reinterpret_cast<LPARAM>(label.c_str()));

        if (item == CB_ERR || item == CB_ERRSPACE) {
            continue;
        }

        SendMessageW(
            g_voiceCombo,
            CB_SETITEMDATA,
            static_cast<WPARAM>(item),
            static_cast<LPARAM>(index));

        if (firstVoice == CB_ERR) {
            firstVoice = static_cast<int>(item);
        }

        if (voice.engine == spokenloom::speech::SpeechEngineKind::Sapi5) {
            ++sapiCount;
            if (firstSapi == CB_ERR) {
                firstSapi = static_cast<int>(item);
            }
        } else {
            ++oneCoreCount;
        }
    }

    if (firstSapi != CB_ERR) {
        SendMessageW(g_voiceCombo, CB_SETCURSEL, firstSapi, 0);
    } else if (firstVoice != CB_ERR) {
        SendMessageW(g_voiceCombo, CB_SETCURSEL, firstVoice, 0);
    }

    std::wstring note;
    if (!sapiError.empty()) {
        note = sapiError;
    }
    if (!oneCoreError.empty()) {
        if (!note.empty()) {
            note += L" ";
        }
        note += oneCoreError;
    }

    updateStatusText(sapiCount, oneCoreCount, note);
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

    AppendMenuW(fileMenu, MF_STRING, IDM_FILE_REFRESH_VOICES, L"&Refresh speech voices");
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
    case WM_CREATE: {
        CreateWindowExW(
            0,
            L"STATIC",
            L"Installed speech voices:",
            WS_CHILD | WS_VISIBLE | SS_LEFT,
            16,
            16,
            220,
            20,
            window,
            reinterpret_cast<HMENU>(IDC_SPEECH_VOICE_LABEL),
            g_instance,
            nullptr);

        g_voiceCombo = CreateWindowExW(
            WS_EX_CLIENTEDGE,
            L"COMBOBOX",
            L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST |
                CBS_HASSTRINGS | WS_VSCROLL,
            16,
            40,
            620,
            250,
            window,
            reinterpret_cast<HMENU>(IDC_SPEECH_VOICE_COMBO),
            g_instance,
            nullptr);

        g_statusText = CreateWindowExW(
            0,
            L"STATIC",
            L"Discovering installed speech voices...",
            WS_CHILD | WS_VISIBLE | SS_LEFT,
            16,
            82,
            640,
            64,
            window,
            reinterpret_cast<HMENU>(IDC_STATUS_TEXT),
            g_instance,
            nullptr);

        if (g_voiceCombo == nullptr || g_statusText == nullptr) {
            return -1;
        }

        refreshVoices();
        return 0;
    }

    case WM_SIZE: {
        const int width = LOWORD(lParam);
        const int usableWidth = width > 32 ? width - 32 : 1;

        if (g_voiceCombo != nullptr) {
            MoveWindow(g_voiceCombo, 16, 40, usableWidth, 300, TRUE);
        }
        if (g_statusText != nullptr) {
            MoveWindow(g_statusText, 16, 82, usableWidth, 72, TRUE);
        }
        return 0;
    }

    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDM_FILE_REFRESH_VOICES:
            refreshVoices();
            return 0;

        case IDM_FILE_OPTIONS:
            if (spokenloom::app::showOptionsDialog(
                    g_instance,
                    window,
                    g_settings) == IDOK) {
                InvalidateRect(window, nullptr, TRUE);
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

    try {
        winrt::init_apartment(winrt::apartment_type::single_threaded);
    } catch (const winrt::hresult_error&) {
        MessageBoxW(
            nullptr,
            L"Windows speech services could not be initialized.",
            L"Spokenloom",
            MB_OK | MB_ICONERROR);
        return 1;
    }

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
        winrt::uninit_apartment();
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
        260,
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
        winrt::uninit_apartment();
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

    winrt::uninit_apartment();
    return static_cast<int>(message.wParam);
}
