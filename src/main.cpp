#include <windows.h>
#include <commdlg.h>
#include <winrt/base.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "app/OptionsDialog.h"
#include "app/resource.h"
#include "audio/EncoderSettings.h"
#include "audio/Sapi5ToMp3.h"
#include "speech/VoiceCatalog.h"

namespace {

constexpr wchar_t kWindowClassName[] = L"SpokenloomMainWindow";
constexpr wchar_t kWindowTitle[] = L"Spokenloom - Audiobook Creator";
constexpr UINT kConversionFinishedMessage = WM_APP + 1;

HINSTANCE g_instance = nullptr;
HWND g_voiceCombo = nullptr;
HWND g_textEdit = nullptr;
HWND g_createButton = nullptr;
HWND g_cancelButton = nullptr;
HWND g_statusText = nullptr;

spokenloom::audio::EncoderSettings g_settings{};
std::vector<spokenloom::speech::SpeechVoiceInfo> g_voices;
std::thread g_worker;
std::stop_source g_stopSource;
bool g_isConverting = false;
bool g_closeWhenFinished = false;

struct ConversionCompletion {
    bool success{false};
    bool cancelled{false};
    std::wstring message;
    std::wstring destination;
};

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

void setStatus(const std::wstring& message) {
    if (g_statusText == nullptr) {
        return;
    }

    SetWindowTextW(g_statusText, message.c_str());
    NotifyWinEvent(
        EVENT_OBJECT_NAMECHANGE,
        g_statusText,
        OBJID_CLIENT,
        CHILDID_SELF);
}

void updateVoiceStatus(
    std::size_t sapiCount,
    std::size_t oneCoreCount,
    const std::wstring& discoveryNote = {}) {

    std::wstring message =
        L"Found " + std::to_wstring(sapiCount) + L" SAPI 5 voices and " +
        std::to_wstring(oneCoreCount) + L" OneCore voices. "
        L"MP3 export currently uses SAPI 5 voices.";

    if (!discoveryNote.empty()) {
        message += L" ";
        message += discoveryNote;
    }

    setStatus(message);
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

    updateVoiceStatus(sapiCount, oneCoreCount, note);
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

    AppendMenuW(fileMenu, MF_STRING, IDM_FILE_OPEN_TEXT, L"&Open text...");
    AppendMenuW(fileMenu, MF_STRING, IDM_FILE_REFRESH_VOICES, L"&Refresh speech voices");
    AppendMenuW(fileMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(fileMenu, MF_STRING, IDM_FILE_OPTIONS, L"&Options...");
    AppendMenuW(fileMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(fileMenu, MF_STRING, IDM_FILE_EXIT, L"E&xit");
    AppendMenuW(mainMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(fileMenu), L"&File");

    return mainMenu;
}

bool decodeTextFile(const std::vector<char>& bytes, std::wstring& text) {
    text.clear();

    if (bytes.empty()) {
        return true;
    }

    const auto* data = reinterpret_cast<const unsigned char*>(bytes.data());
    const std::size_t size = bytes.size();

    if (size >= 2 && data[0] == 0xFF && data[1] == 0xFE) {
        if (((size - 2) % sizeof(wchar_t)) != 0) {
            return false;
        }

        const auto* wideData = reinterpret_cast<const wchar_t*>(data + 2);
        text.assign(wideData, wideData + (size - 2) / sizeof(wchar_t));
        return true;
    }

    std::size_t offset = 0;
    if (size >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF) {
        offset = 3;
    }

    if (size - offset > static_cast<std::size_t>((std::numeric_limits<int>::max)())) {
        return false;
    }

    const int inputLength = static_cast<int>(size - offset);
    if (inputLength == 0) {
        return true;
    }

    int required = MultiByteToWideChar(
        CP_UTF8,
        MB_ERR_INVALID_CHARS,
        reinterpret_cast<const char*>(data + offset),
        inputLength,
        nullptr,
        0);

    UINT codePage = CP_UTF8;
    DWORD flags = MB_ERR_INVALID_CHARS;

    if (required == 0) {
        codePage = CP_ACP;
        flags = 0;
        required = MultiByteToWideChar(
            codePage,
            flags,
            reinterpret_cast<const char*>(data + offset),
            inputLength,
            nullptr,
            0);
    }

    if (required == 0) {
        return false;
    }

    text.resize(static_cast<std::size_t>(required));
    return MultiByteToWideChar(
        codePage,
        flags,
        reinterpret_cast<const char*>(data + offset),
        inputLength,
        text.data(),
        required) == required;
}

void openTextFile(HWND owner) {
    std::vector<wchar_t> path(32'768, L'\0');

    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.lpstrFilter =
        L"Text files (*.txt)\0*.txt\0All files (*.*)\0*.*\0\0";
    dialog.lpstrFile = path.data();
    dialog.nMaxFile = static_cast<DWORD>(path.size());
    dialog.lpstrDefExt = L"txt";
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;

    if (!GetOpenFileNameW(&dialog)) {
        return;
    }

    std::ifstream file(std::filesystem::path(path.data()), std::ios::binary);
    if (!file) {
        MessageBoxW(owner, L"Spokenloom could not open that text file.",
                    L"Open text", MB_OK | MB_ICONERROR);
        return;
    }

    std::vector<char> bytes(
        (std::istreambuf_iterator<char>(file)),
        std::istreambuf_iterator<char>());

    std::wstring text;
    if (!decodeTextFile(bytes, text)) {
        MessageBoxW(owner,
                    L"Spokenloom could not decode this text file. "
                    L"Use UTF-8 or UTF-16 little-endian text.",
                    L"Open text", MB_OK | MB_ICONERROR);
        return;
    }

    SetWindowTextW(g_textEdit, text.c_str());
    setStatus(L"Loaded text file: " + std::wstring(path.data()));
    SetFocus(g_textEdit);
}

bool chooseMp3Destination(HWND owner, std::wstring& destination) {
    std::vector<wchar_t> path(32'768, L'\0');

    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.lpstrFilter =
        L"MP3 audio files (*.mp3)\0*.mp3\0All files (*.*)\0*.*\0\0";
    dialog.lpstrFile = path.data();
    dialog.nMaxFile = static_cast<DWORD>(path.size());
    dialog.lpstrDefExt = L"mp3";
    dialog.Flags = OFN_PATHMUSTEXIST | OFN_OVERWRITEPROMPT | OFN_HIDEREADONLY;

    if (!GetSaveFileNameW(&dialog)) {
        return false;
    }

    destination = path.data();
    return true;
}

void setConversionControls(bool converting) {
    EnableWindow(g_voiceCombo, converting ? FALSE : TRUE);
    EnableWindow(g_textEdit, converting ? FALSE : TRUE);
    EnableWindow(g_createButton, converting ? FALSE : TRUE);
    EnableWindow(g_cancelButton, converting ? TRUE : FALSE);
}

void beginMp3Conversion(HWND window) {
    if (g_isConverting) {
        return;
    }

    const int selectedItem = static_cast<int>(
        SendMessageW(g_voiceCombo, CB_GETCURSEL, 0, 0));

    if (selectedItem == CB_ERR) {
        MessageBoxW(window, L"Select an installed SAPI 5 voice first.",
                    L"Create MP3", MB_OK | MB_ICONWARNING);
        return;
    }

    const LRESULT voiceIndex = SendMessageW(
        g_voiceCombo,
        CB_GETITEMDATA,
        static_cast<WPARAM>(selectedItem),
        0);

    if (voiceIndex < 0 ||
        static_cast<std::size_t>(voiceIndex) >= g_voices.size()) {
        MessageBoxW(window, L"Refresh the speech voice list and try again.",
                    L"Create MP3", MB_OK | MB_ICONWARNING);
        return;
    }

    const auto selectedVoice = g_voices[static_cast<std::size_t>(voiceIndex)];
    if (selectedVoice.engine != spokenloom::speech::SpeechEngineKind::Sapi5) {
        MessageBoxW(
            window,
            L"That is a Windows OneCore voice. OneCore voices are discovered "
            L"and listed, but the first MP3 export path currently uses SAPI 5. "
            L"OneCore synthesis is the next provider to connect.",
            L"OneCore voice",
            MB_OK | MB_ICONINFORMATION);
        return;
    }

    const int textLength = GetWindowTextLengthW(g_textEdit);
    if (textLength <= 0) {
        MessageBoxW(window, L"Enter text or open a text file first.",
                    L"Create MP3", MB_OK | MB_ICONWARNING);
        SetFocus(g_textEdit);
        return;
    }

    std::wstring text(static_cast<std::size_t>(textLength) + 1, L'\0');
    GetWindowTextW(g_textEdit, text.data(), textLength + 1);
    text.resize(static_cast<std::size_t>(textLength));

    std::wstring destination;
    if (!chooseMp3Destination(window, destination)) {
        return;
    }

    if (g_worker.joinable()) {
        g_worker.join();
    }

    g_stopSource = std::stop_source{};
    const std::stop_token stopToken = g_stopSource.get_token();
    const auto settings = g_settings;

    g_isConverting = true;
    g_closeWhenFinished = false;
    setConversionControls(true);

    setStatus(
        L"Creating MP3 with " + selectedVoice.displayName +
        L". Audio is encoded directly to the final MP3 file.");

    g_worker = std::thread(
        [window, selectedVoice, text = std::move(text),
         destination, settings, stopToken]() mutable {

            auto completion = std::make_unique<ConversionCompletion>();
            completion->destination = destination;

            std::string error;
            completion->success = spokenloom::audio::createSapi5Mp3(
                selectedVoice,
                text,
                std::filesystem::path(destination),
                settings,
                stopToken,
                error);

            completion->cancelled = !completion->success &&
                stopToken.stop_requested();

            if (completion->success) {
                completion->message = L"MP3 created successfully.";
            } else if (completion->cancelled) {
                completion->message =
                    L"Conversion cancelled. The incomplete MP3 was removed.";
            } else {
                completion->message = L"MP3 conversion failed: ";
                completion->message.append(error.begin(), error.end());
            }

            auto* result = completion.release();
            if (!PostMessageW(
                    window,
                    kConversionFinishedMessage,
                    0,
                    reinterpret_cast<LPARAM>(result))) {
                delete result;
            }
        });
}

LRESULT CALLBACK mainWindowProcedure(
    HWND window,
    UINT message,
    WPARAM wParam,
    LPARAM lParam) {

    switch (message) {
    case WM_CREATE:
        CreateWindowExW(
            0, L"STATIC", L"Installed speech voices:",
            WS_CHILD | WS_VISIBLE | SS_LEFT,
            16, 14, 240, 20,
            window, nullptr, g_instance, nullptr);

        g_voiceCombo = CreateWindowExW(
            WS_EX_CLIENTEDGE,
            L"COMBOBOX",
            L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST |
                CBS_HASSTRINGS | WS_VSCROLL,
            16, 36, 820, 220,
            window,
            reinterpret_cast<HMENU>(IDC_SPEECH_VOICE_COMBO),
            g_instance,
            nullptr);

        CreateWindowExW(
            0, L"STATIC", L"Text to read (or use File > Open text):",
            WS_CHILD | WS_VISIBLE | SS_LEFT,
            16, 76, 360, 20,
            window, nullptr, g_instance, nullptr);

        g_textEdit = CreateWindowExW(
            WS_EX_CLIENTEDGE,
            L"EDIT",
            L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_LEFT | ES_MULTILINE |
                ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL,
            16, 98, 820, 430,
            window,
            reinterpret_cast<HMENU>(IDC_TEXT_EDIT),
            g_instance,
            nullptr);

        g_createButton = CreateWindowExW(
            0, L"BUTTON", L"Create MP3...",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
            16, 542, 124, 30,
            window,
            reinterpret_cast<HMENU>(IDC_CREATE_MP3),
            g_instance,
            nullptr);

        g_cancelButton = CreateWindowExW(
            0, L"BUTTON", L"Cancel conversion",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            150, 542, 150, 30,
            window,
            reinterpret_cast<HMENU>(IDC_CANCEL_CONVERSION),
            g_instance,
            nullptr);

        g_statusText = CreateWindowExW(
            0, L"STATIC", L"Discovering installed speech voices...",
            WS_CHILD | WS_VISIBLE | SS_LEFT,
            16, 584, 820, 52,
            window,
            reinterpret_cast<HMENU>(IDC_STATUS_TEXT),
            g_instance,
            nullptr);

        if (g_voiceCombo == nullptr || g_textEdit == nullptr ||
            g_createButton == nullptr || g_cancelButton == nullptr ||
            g_statusText == nullptr) {
            return -1;
        }

        EnableWindow(g_cancelButton, FALSE);
        refreshVoices();
        return 0;

    case WM_SIZE: {
        const int width = LOWORD(lParam);
        const int height = HIWORD(lParam);
        const int usableWidth = (std::max)(1, width - 32);
        const int editHeight = (std::max)(120, height - 250);

        if (g_voiceCombo != nullptr) {
            MoveWindow(g_voiceCombo, 16, 36, usableWidth, 220, TRUE);
        }
        if (g_textEdit != nullptr) {
            MoveWindow(g_textEdit, 16, 98, usableWidth, editHeight, TRUE);
        }
        if (g_createButton != nullptr) {
            MoveWindow(g_createButton, 16, editHeight + 114, 124, 30, TRUE);
        }
        if (g_cancelButton != nullptr) {
            MoveWindow(g_cancelButton, 150, editHeight + 114, 150, 30, TRUE);
        }
        if (g_statusText != nullptr) {
            MoveWindow(g_statusText, 16, editHeight + 156, usableWidth, 52, TRUE);
        }
        return 0;
    }

    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDM_FILE_OPEN_TEXT:
            if (!g_isConverting) {
                openTextFile(window);
            }
            return 0;

        case IDM_FILE_REFRESH_VOICES:
            if (!g_isConverting) {
                refreshVoices();
            }
            return 0;

        case IDM_FILE_OPTIONS:
            if (!g_isConverting &&
                spokenloom::app::showOptionsDialog(
                    g_instance,
                    window,
                    g_settings) == IDOK) {
                setStatus(
                    L"Output settings: " + channelName(g_settings.outputChannels) +
                    L", " + std::to_wstring(g_settings.outputSampleRateHz) +
                    L" Hz, " + std::to_wstring(g_settings.targetBitrateBps) +
                    L" bits per second.");
            }
            return 0;

        case IDC_CREATE_MP3:
            beginMp3Conversion(window);
            return 0;

        case IDC_CANCEL_CONVERSION:
            if (g_isConverting) {
                g_stopSource.request_stop();
                setStatus(
                    L"Cancellation requested. The current speech segment will "
                    L"finish before the incomplete MP3 is removed.");
            }
            return 0;

        case IDM_FILE_EXIT:
            SendMessageW(window, WM_CLOSE, 0, 0);
            return 0;

        default:
            break;
        }
        break;

    case kConversionFinishedMessage: {
        std::unique_ptr<ConversionCompletion> completion(
            reinterpret_cast<ConversionCompletion*>(lParam));

        if (g_worker.joinable()) {
            g_worker.join();
        }

        g_isConverting = false;
        setConversionControls(false);

        if (completion->success) {
            setStatus(
                L"Finished: " + completion->destination +
                L". The MP3 was written without an intermediate WAV file.");
            MessageBoxW(
                window,
                completion->message.c_str(),
                L"Spokenloom",
                MB_OK | MB_ICONINFORMATION);
        } else {
            setStatus(completion->message);
            if (!completion->cancelled) {
                MessageBoxW(
                    window,
                    completion->message.c_str(),
                    L"MP3 conversion failed",
                    MB_OK | MB_ICONERROR);
            }
        }

        if (g_closeWhenFinished) {
            DestroyWindow(window);
        }
        return 0;
    }

    case WM_CLOSE:
        if (g_isConverting) {
            g_closeWhenFinished = true;
            g_stopSource.request_stop();
            setStatus(
                L"Closing after the current speech segment stops and the "
                L"incomplete output is removed.");
            return 0;
        }
        DestroyWindow(window);
        return 0;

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
        900,
        720,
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

    // Give NVDA and keyboard users a useful, predictable starting point.
    // The main screen's tab order continues from this voice selector.
    if (g_voiceCombo != nullptr && IsWindowVisible(window)) {
        SetFocus(g_voiceCombo);
    }

    ACCEL acceleratorEntries[] = {
        { static_cast<BYTE>(FVIRTKEY | FCONTROL), VK_OEM_COMMA, IDM_FILE_OPTIONS }
    };
    HACCEL accelerators = CreateAcceleratorTableW(
        acceleratorEntries,
        static_cast<int>(std::size(acceleratorEntries)));

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        // The main window is a normal Win32 window rather than a dialog
        // resource. Route its keyboard messages through the dialog manager
        // so WS_TABSTOP controls support Tab, Shift+Tab and dialog-style
        // keyboard navigation for screen-reader and keyboard users.
        if (accelerators != nullptr &&
            TranslateAcceleratorW(window, accelerators, &message)) {
            continue;
        }

        if (IsDialogMessageW(window, &message)) {
            continue;
        }

        TranslateMessage(&message);
        DispatchMessageW(&message);
    }

    if (accelerators != nullptr) {
        DestroyAcceleratorTable(accelerators);
    }

    if (g_worker.joinable()) {
        g_stopSource.request_stop();
        g_worker.join();
    }

    winrt::uninit_apartment();
    return static_cast<int>(message.wParam);
}
