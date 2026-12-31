#include <windows.h>
#include <commdlg.h>
#include <commctrl.h>
#include <winrt/base.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <limits>
#include <memory>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "app/OptionsDialog.h"
#include "app/UserPreferences.h"
#include "app/ThirdPartyNoticesDialog.h"
#include "app/LiveRegionAnnouncer.h"
#include "app/SpeechCredentialStore.h"
#include "app/SpeechServiceDialog.h"
#include "app/resource.h"
#include "audio/EncoderSettings.h"
#include "audio/ConversionMetrics.h"
#include "audio/Sapi5ToMp3.h"
#include "audio/Sapi5ToOpus.h"
#include "documents/DocumentReader.h"
#include "speech/VoiceCatalog.h"
#include "speech/SapiRateAdjustment.h"
#include "speech/Sapi5SpeechProvider.h"
#include "speech/OpenAiCompatibleSpeechProvider.h"

namespace {

constexpr wchar_t kWindowClassName[] = L"SpokenloomMainWindow";
constexpr wchar_t kWindowTitle[] = L"Spokenloom - Audiobook Creator";
constexpr UINT kConversionFinishedMessage = WM_APP + 1;
constexpr UINT kConversionProgressMessage = WM_APP + 2;
constexpr UINT kBatchItemStartedMessage = WM_APP + 3;
constexpr UINT kBatchProgressMessage = WM_APP + 4;

HINSTANCE g_instance = nullptr;
HWND g_mainDialog = nullptr;
HWND g_voiceLabel = nullptr;
HWND g_voiceCombo = nullptr;
HWND g_textLabel = nullptr;
HWND g_textEdit = nullptr;
HWND g_textModeHelp = nullptr;
HWND g_createButton = nullptr;
HWND g_cancelButton = nullptr;
HWND g_statusText = nullptr;
HWND g_progressLabel = nullptr;
HWND g_progressBar = nullptr;
HWND g_progressPercent = nullptr;
int g_lastAnnouncedProgress = -10;
spokenloom::app::LiveRegionAnnouncer g_statusAnnouncer;
int g_sapiRateAdjustment = spokenloom::speech::kDefaultSapiRateAdjustment;

spokenloom::audio::EncoderSettings g_settings{};
std::vector<spokenloom::speech::SpeechVoiceInfo> g_voices;
std::thread g_worker;
std::stop_source g_stopSource;
bool g_isConverting = false;
bool g_showTextEditor = true;
std::wstring g_defaultOutputDirectory;
spokenloom::speech::SpeechEngineKind g_preferredVoiceEngine{
    spokenloom::speech::SpeechEngineKind::Sapi5};
std::wstring g_preferredVoiceId;
spokenloom::speech::OpenAiCompatibleSpeechSettings g_openAiCompatibleSpeech;
std::filesystem::path g_currentSourcePath;
std::size_t g_batchCurrentIndex = 0;
std::size_t g_batchTotal = 0;
std::wstring g_batchCurrentName;

struct ConversionCompletion {
    bool success{false};
    bool cancelled{false};
    std::wstring message;
    std::wstring destination;
    bool batch{false};
    std::size_t succeeded{0};
    std::size_t failed{0};
    std::wstring performanceSummary;
};

struct BatchItemStarted {
    std::size_t index{0};
    std::size_t total{0};
    std::wstring name;
};

void loadSavedPreferences() {
    spokenloom::app::UserPreferences preferences;
    std::wstring error;
    if (!spokenloom::app::loadUserPreferences(preferences, error)) {
        MessageBoxW(
            nullptr,
            error.c_str(),
            L"Spokenloom preferences",
            MB_OK | MB_ICONWARNING);
    }

    g_settings = preferences.encoderSettings;
    g_showTextEditor = preferences.showTextEditor;
    g_sapiRateAdjustment = spokenloom::speech::clampSapiRateAdjustment(
        preferences.sapiRateAdjustment);
    g_defaultOutputDirectory = std::move(preferences.defaultOutputDirectory);
    g_preferredVoiceEngine = preferences.preferredVoiceEngine;
    g_preferredVoiceId = std::move(preferences.preferredVoiceId);
    g_openAiCompatibleSpeech = std::move(preferences.openAiCompatibleSpeech);
}

bool saveCurrentPreferences(std::wstring& error) {
    spokenloom::app::UserPreferences preferences;
    preferences.encoderSettings = g_settings;
    preferences.showTextEditor = g_showTextEditor;
    preferences.sapiRateAdjustment =
        spokenloom::speech::clampSapiRateAdjustment(g_sapiRateAdjustment);
    preferences.defaultOutputDirectory = g_defaultOutputDirectory;
    preferences.preferredVoiceEngine = g_preferredVoiceEngine;
    preferences.preferredVoiceId = g_preferredVoiceId;
    preferences.openAiCompatibleSpeech = g_openAiCompatibleSpeech;
    return spokenloom::app::saveUserPreferences(preferences, error);
}

std::wstring audioFileExtension(
    spokenloom::audio::OutputContainer outputContainer) {
    return outputContainer == spokenloom::audio::OutputContainer::OggOpus
        ? L".opus"
        : L".mp3";
}

bool buildUniqueOutputPath(
    const std::filesystem::path& directory,
    const std::wstring& requestedBaseName,
    spokenloom::audio::OutputContainer outputContainer,
    std::filesystem::path& destination,
    std::string& error) {

    error.clear();
    std::error_code filesystemError;
    if (!std::filesystem::is_directory(directory, filesystemError) ||
        filesystemError) {
        error = "The selected output folder no longer exists or cannot be accessed.";
        return false;
    }

    std::wstring baseName = requestedBaseName;
    while (!baseName.empty() &&
           (baseName.back() == L' ' || baseName.back() == L'.')) {
        baseName.pop_back();
    }
    if (baseName.empty()) {
        baseName = L"Spokenloom audiobook";
    }

    const std::wstring extension = audioFileExtension(outputContainer);
    for (std::size_t suffix = 1; suffix <= 10'000; ++suffix) {
        std::wstring filename = baseName;
        if (suffix > 1) {
            filename += L" (" + std::to_wstring(suffix) + L")";
        }
        filename += extension;

        const auto candidate = directory / filename;
        filesystemError.clear();
        const bool exists = std::filesystem::exists(candidate, filesystemError);
        if (filesystemError) {
            error = "Windows could not check whether the output filename already exists.";
            return false;
        }
        if (!exists) {
            destination = candidate;
            return true;
        }
    }

    error = "Too many files already use this audiobook name in the output folder.";
    return false;
}

std::wstring suggestedAudioBaseName(const std::filesystem::path& sourcePath) {
    if (sourcePath.empty()) {
        return L"Spokenloom audiobook";
    }
    const std::wstring stem = sourcePath.stem().wstring();
    return stem.empty() ? L"Spokenloom audiobook" : stem;
}

struct ProcessCpuSnapshot {
    ULONGLONG kernelTicks{0};
    ULONGLONG userTicks{0};
    bool valid{false};
};

ULONGLONG fileTimeTicks(const FILETIME& value) noexcept {
    ULARGE_INTEGER combined{};
    combined.LowPart = value.dwLowDateTime;
    combined.HighPart = value.dwHighDateTime;
    return combined.QuadPart;
}

ProcessCpuSnapshot captureProcessCpu() noexcept {
    FILETIME creation{};
    FILETIME exit{};
    FILETIME kernel{};
    FILETIME user{};
    if (!GetProcessTimes(
            GetCurrentProcess(),
            &creation,
            &exit,
            &kernel,
            &user)) {
        return {};
    }

    return ProcessCpuSnapshot{
        fileTimeTicks(kernel),
        fileTimeTicks(user),
        true
    };
}

std::wstring formatTenthsOfSeconds(std::chrono::nanoseconds value) {
    const auto safeNanoseconds = (std::max)(
        std::int64_t{0},
        value.count());
    const std::int64_t tenths =
        (safeNanoseconds + 50'000'000LL) / 100'000'000LL;
    return std::to_wstring(tenths / 10) + L"." +
        std::to_wstring(tenths % 10);
}

std::wstring makePerformanceSummary(
    const spokenloom::audio::ConversionMetrics& metrics,
    std::chrono::steady_clock::duration elapsed,
    const ProcessCpuSnapshot& cpuStarted,
    const ProcessCpuSnapshot& cpuFinished) {

    const auto elapsedNanoseconds =
        std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed);

    std::wstring summary =
        L"\n\nPerformance measurements:\n"
        L"Speech/provider and PCM preparation: " +
        formatTenthsOfSeconds(metrics.speechAndPcmPreparation) + L" seconds\n"
        L"Encoder writes: " +
        formatTenthsOfSeconds(metrics.encoderWrite) + L" seconds\n"
        L"Encoder finalisation: " +
        formatTenthsOfSeconds(metrics.encoderFinalisation) + L" seconds\n"
        L"Total elapsed: " +
        formatTenthsOfSeconds(elapsedNanoseconds) + L" seconds.";

    if (metrics.generatedAudioDuration.count() > 0 &&
        elapsedNanoseconds.count() > 0) {
        const long double audioSeconds =
            static_cast<long double>(metrics.generatedAudioDuration.count()) /
            1'000'000'000.0L;
        const long double wallSeconds =
            static_cast<long double>(elapsedNanoseconds.count()) /
            1'000'000'000.0L;
        const long double realtimeFactor = audioSeconds / wallSeconds;
        const std::uint64_t factorHundredths = static_cast<std::uint64_t>(
            (std::max)(0.0L, realtimeFactor * 100.0L + 0.5L));
        summary += L"\nGenerated audio duration: " +
            formatTenthsOfSeconds(metrics.generatedAudioDuration) + L" seconds"
            L"\nGeneration speed: " +
            std::to_wstring(factorHundredths / 100U) + L"." +
            (factorHundredths % 100U < 10U ? L"0" : L"") +
            std::to_wstring(factorHundredths % 100U) +
            L" times real time (higher is faster).";
    }

    if (cpuStarted.valid && cpuFinished.valid && elapsedNanoseconds.count() > 0) {
        const ULONGLONG kernelDelta =
            cpuFinished.kernelTicks >= cpuStarted.kernelTicks
                ? cpuFinished.kernelTicks - cpuStarted.kernelTicks
                : 0;
        const ULONGLONG userDelta =
            cpuFinished.userTicks >= cpuStarted.userTicks
                ? cpuFinished.userTicks - cpuStarted.userTicks
                : 0;
        const long double cpuSeconds =
            static_cast<long double>(kernelDelta + userDelta) / 10'000'000.0L;
        const long double wallSeconds =
            static_cast<long double>(elapsedNanoseconds.count()) / 1'000'000'000.0L;
        const long double coreEquivalent = cpuSeconds / wallSeconds;
        const auto coreTenths = static_cast<std::uint64_t>(
            (std::max)(0.0L, coreEquivalent * 10.0L + 0.5L));
        const DWORD logicalProcessorCount =
            GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);

        summary += L"\nAverage Spokenloom process CPU: about " +
            std::to_wstring(coreTenths / 10U) + L"." +
            std::to_wstring(coreTenths % 10U) + L" logical cores";
        if (logicalProcessorCount > 0) {
            summary += L" out of " +
                std::to_wstring(logicalProcessorCount);
        }
        summary += L". A separate out-of-process speech engine is not included.";
    }

    return summary;
}

std::wstring channelName(spokenloom::audio::ChannelLayout channels) {
    return channels == spokenloom::audio::ChannelLayout::Stereo
        ? L"Stereo"
        : L"Mono";
}

std::wstring voiceLabel(const spokenloom::speech::SpeechVoiceInfo& voice) {
    if (voice.engine == spokenloom::speech::SpeechEngineKind::Sapi5) {
        if (!voice.vendor.empty()) {
            return L"SAPI 5 (" + voice.vendor + L"): " + voice.displayName;
        }
        return L"SAPI 5: " + voice.displayName;
    }

    if (voice.engine == spokenloom::speech::SpeechEngineKind::OpenAiCompatible) {
        return L"OpenAI-compatible (" + voice.vendor + L"): " +
            voice.displayName;
    }
    return L"Windows OneCore: " + voice.displayName;
}

std::wstring utf8ToWide(const std::string& value) {
    if (value.empty()) {
        return {};
    }

    if (value.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)())) {
        return L"The operation failed with an error message that was too long.";
    }

    const int inputLength = static_cast<int>(value.size());
    const int required = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), inputLength, nullptr, 0);

    if (required <= 0) {
        return L"The operation failed. See the build or diagnostic output for details.";
    }

    std::wstring result(static_cast<std::size_t>(required), L'\0');
    if (MultiByteToWideChar(
            CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), inputLength,
            result.data(), required) != required) {
        return L"The operation failed. See the build or diagnostic output for details.";
    }

    return result;
}

void setStatus(const std::wstring& message) {
    if (g_statusText == nullptr || !IsWindow(g_statusText)) {
        return;
    }

    SetWindowTextW(g_statusText, message.c_str());

    // The status control is a standard static text control. Notify
    // accessibility clients that its accessible name/text has changed.
    g_statusAnnouncer.announce();
}

void updateVoiceStatus(
    std::size_t sapiCount,
    std::size_t oneCoreCount,
    std::size_t openAiCount,
    const std::wstring& discoveryNote = {}) {

    std::wstring message =
        L"Speech voices found: " + std::to_wstring(sapiCount) +
        L" SAPI 5; " + std::to_wstring(oneCoreCount) +
        L" Windows OneCore; " + std::to_wstring(openAiCount) +
        L" OpenAI-compatible. Choose a voice from the list.";

    if (!discoveryNote.empty()) {
        message += L" ";
        message += discoveryNote;
    }

    setStatus(message);
}

void refreshVoices() {
    if (g_voiceCombo == nullptr || !IsWindow(g_voiceCombo)) {
        return;
    }

    std::wstring sapiError;
    std::wstring oneCoreError;

    auto sapiVoices = spokenloom::speech::enumerateSapi5Voices(sapiError);
    auto oneCoreVoices = spokenloom::speech::enumerateOneCoreVoices(oneCoreError);

    g_voices.clear();
    g_voices.reserve(
        sapiVoices.size() + oneCoreVoices.size() +
        (g_openAiCompatibleSpeech.enabled ? 1U : 0U));

    for (auto& voice : sapiVoices) {
        g_voices.push_back(std::move(voice));
    }
    for (auto& voice : oneCoreVoices) {
        g_voices.push_back(std::move(voice));
    }

    if (g_openAiCompatibleSpeech.enabled &&
        !g_openAiCompatibleSpeech.baseUrl.empty() &&
        !g_openAiCompatibleSpeech.model.empty() &&
        !g_openAiCompatibleSpeech.voice.empty()) {
        spokenloom::speech::SpeechVoiceInfo serviceVoice;
        serviceVoice.engine =
            spokenloom::speech::SpeechEngineKind::OpenAiCompatible;
        serviceVoice.id =
            L"OpenAI-compatible|" + g_openAiCompatibleSpeech.model +
            L"|" + g_openAiCompatibleSpeech.voice;
        serviceVoice.displayName =
            g_openAiCompatibleSpeech.model + L" — " +
            g_openAiCompatibleSpeech.voice;
        serviceVoice.vendor = L"OpenAI-compatible";
        serviceVoice.description =
            L"Speech generated by the configured OpenAI-compatible endpoint.";
        g_voices.push_back(std::move(serviceVoice));
    }

    SendMessageW(g_voiceCombo, CB_RESETCONTENT, 0, 0);

    int firstSapi = CB_ERR;
    int firstVoice = CB_ERR;
    int preferredVoice = CB_ERR;
    std::size_t sapiCount = 0;
    std::size_t oneCoreCount = 0;
    std::size_t openAiCount = 0;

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
        if (voice.engine == g_preferredVoiceEngine &&
            voice.id == g_preferredVoiceId) {
            preferredVoice = static_cast<int>(item);
        }

        if (voice.engine == spokenloom::speech::SpeechEngineKind::Sapi5) {
            ++sapiCount;
            if (firstSapi == CB_ERR) {
                firstSapi = static_cast<int>(item);
            }
        } else if (voice.engine ==
                   spokenloom::speech::SpeechEngineKind::WindowsOneCore) {
            ++oneCoreCount;
        } else {
            ++openAiCount;
        }
    }

    if (preferredVoice != CB_ERR) {
        SendMessageW(g_voiceCombo, CB_SETCURSEL, preferredVoice, 0);
    } else if (firstSapi != CB_ERR) {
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

    updateVoiceStatus(sapiCount, oneCoreCount, openAiCount, note);
}

void layoutMainDialog(HWND dialog) {
    if (dialog == nullptr || !IsWindow(dialog)) {
        return;
    }

    RECT client{};
    GetClientRect(dialog, &client);

    const int width = (std::max)(1, static_cast<int>(client.right - client.left));
    const int height = (std::max)(1, static_cast<int>(client.bottom - client.top));
    const int usableWidth = (std::max)(1, width - 32);

    if (g_voiceLabel != nullptr) {
        MoveWindow(g_voiceLabel, 16, 12, usableWidth, 20, TRUE);
    }
    if (g_voiceCombo != nullptr) {
        MoveWindow(g_voiceCombo, 16, 36, usableWidth, 190, TRUE);
    }

    const int buttonY = (std::max)(100, height - 112);
    const int progressLabelY = buttonY + 34;
    const int progressBarY = buttonY + 54;
    const int statusY = (std::max)(progressBarY + 42, height - 34);

    if (g_showTextEditor) {
        if (g_textLabel != nullptr) {
            MoveWindow(g_textLabel, 16, 72, usableWidth, 20, TRUE);
        }
        if (g_textEdit != nullptr) {
            const int editHeight = (std::max)(80, buttonY - 110);
            MoveWindow(g_textEdit, 16, 96, usableWidth, editHeight, TRUE);
        }
    } else if (g_textModeHelp != nullptr) {
        MoveWindow(g_textModeHelp, 16, 78, usableWidth, 54, TRUE);
    }

    if (g_createButton != nullptr) {
        MoveWindow(g_createButton, 16, buttonY, 136, 30, TRUE);
    }
    if (g_cancelButton != nullptr) {
        MoveWindow(g_cancelButton, 164, buttonY, 160, 30, TRUE);
    }
    if (g_progressLabel != nullptr) {
        MoveWindow(g_progressLabel, 16, progressLabelY, usableWidth - 96, 18, TRUE);
    }
    if (g_progressPercent != nullptr) {
        MoveWindow(
            g_progressPercent,
            width - 112,
            progressLabelY - 2,
            96,
            22,
            TRUE);
    }
    if (g_progressBar != nullptr) {
        // A taller, high-contrast native bar is easier to locate visually.
        MoveWindow(g_progressBar, 16, progressBarY, usableWidth, 34, TRUE);
    }
    if (g_statusText != nullptr) {
        MoveWindow(g_statusText, 16, statusY, usableWidth, 30, TRUE);
    }
}

void focusMainEntryPoint() {
    if (g_mainDialog == nullptr || !IsWindow(g_mainDialog) ||
        !IsWindowVisible(g_mainDialog) ||
        g_voiceCombo == nullptr || !IsWindow(g_voiceCombo) ||
        !IsWindowEnabled(g_voiceCombo)) {
        return;
    }

    // Options is a separate modal dialog. Its close operation can return
    // focus to the frame/menu instead of a child control. Always restore a
    // real, visible child control so IsDialogMessage keeps working.
    SetFocus(g_voiceCombo);
    NotifyWinEvent(
        EVENT_OBJECT_FOCUS,
        g_voiceCombo,
        OBJID_CLIENT,
        CHILDID_SELF);
}

void applyTextEditorVisibility() {
    const int editorVisibility = g_showTextEditor ? SW_SHOW : SW_HIDE;

    if (g_textLabel != nullptr) {
        ShowWindow(g_textLabel, editorVisibility);
    }
    if (g_textEdit != nullptr) {
        ShowWindow(g_textEdit, editorVisibility);
        EnableWindow(
            g_textEdit,
            g_showTextEditor && !g_isConverting ? TRUE : FALSE);
    }
    if (g_textModeHelp != nullptr) {
        ShowWindow(g_textModeHelp, g_showTextEditor ? SW_HIDE : SW_SHOW);
    }

    layoutMainDialog(g_mainDialog);

    // Do this for both directions. When the editor is hidden, focus must
    // never remain on that now-invisible control or on the parent frame.
    focusMainEntryPoint();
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

    AppendMenuW(fileMenu, MF_STRING, IDM_FILE_OPEN_TEXT, L"&Open book...");
    AppendMenuW(fileMenu, MF_STRING, IDM_FILE_BATCH_CONVERT, L"Convert &multiple books...");
    AppendMenuW(fileMenu, MF_STRING, IDM_FILE_REFRESH_VOICES, L"&Refresh speech voices");
    AppendMenuW(fileMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(fileMenu, MF_STRING, IDM_FILE_OPTIONS, L"&Options...");
    AppendMenuW(
        fileMenu,
        MF_STRING,
        IDM_FILE_CONFIGURE_SPEECH_SERVICE,
        L"Configure speech &service...");
    AppendMenuW(fileMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(fileMenu, MF_STRING, IDM_FILE_EXIT, L"E&xit");
    AppendMenuW(mainMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(fileMenu), L"&File");

    HMENU helpMenu = CreatePopupMenu();
    if (helpMenu == nullptr) {
        DestroyMenu(mainMenu);
        return nullptr;
    }
    AppendMenuW(
        helpMenu,
        MF_STRING,
        IDM_HELP_THIRD_PARTY_NOTICES,
        L"&Third-party licences...");
    AppendMenuW(mainMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(helpMenu), L"&Help");

    return mainMenu;
}

void openTextFile(HWND owner) {
    std::vector<wchar_t> path(32'768, L'\0');

    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.lpstrFilter =
        L"Supported book files (*.txt;*.doc;*.docx;*.pdf;*.epub)\0"
        L"*.txt;*.doc;*.docx;*.pdf;*.epub\0"
        L"All files (*.*)\0*.*\0\0";
    dialog.lpstrFile = path.data();
    dialog.nMaxFile = static_cast<DWORD>(path.size());
    dialog.lpstrDefExt = L"txt";
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;

    if (!GetOpenFileNameW(&dialog)) {
        return;
    }

    const std::filesystem::path sourcePath(path.data());
    std::wstring text;
    std::string error;
    if (!spokenloom::documents::readDocumentText(sourcePath, text, error)) {
        MessageBoxW(
            owner,
            utf8ToWide(error).c_str(),
            L"Open book",
            MB_OK | MB_ICONERROR);
        return;
    }

    SetWindowTextW(g_textEdit, text.c_str());
    g_currentSourcePath = sourcePath;

    const std::wstring documentName = sourcePath.filename().wstring();
    if (g_showTextEditor) {
        setStatus(
            L"Loaded document: " + documentName +
            L". " + std::to_wstring(text.size()) +
            L" characters are ready. The text editor is visible.");
        SetFocus(g_textEdit);
    } else {
        setStatus(
            L"Loaded document: " + documentName +
            L". " + std::to_wstring(text.size()) +
            L" characters are ready for conversion. The editor is hidden; "
            L"use Create audio to continue.");
        if (g_voiceCombo != nullptr) {
            SetFocus(g_voiceCombo);
        }
    }
}

bool chooseAudioDestination(
    HWND owner,
    spokenloom::audio::OutputContainer outputContainer,
    const std::wstring& suggestedBaseName,
    const std::filesystem::path& initialDirectory,
    std::wstring& destination) {

    std::vector<wchar_t> path(32'768, L'\0');
    const std::wstring suggestedName =
        suggestedBaseName + audioFileExtension(outputContainer);
    const std::size_t copyLength =
        (std::min)(suggestedName.size(), path.size() - 1U);
    std::copy_n(suggestedName.data(), copyLength, path.data());

    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    const bool opus =
        outputContainer == spokenloom::audio::OutputContainer::OggOpus;
    dialog.lpstrFilter = opus
        ? L"Ogg Opus audio files (*.opus)\0*.opus\0All files (*.*)\0*.*\0\0"
        : L"MP3 audio files (*.mp3)\0*.mp3\0All files (*.*)\0*.*\0\0";
    dialog.lpstrFile = path.data();
    dialog.nMaxFile = static_cast<DWORD>(path.size());
    dialog.lpstrDefExt = opus ? L"opus" : L"mp3";
    const std::wstring initialDirectoryText =
        initialDirectory.empty() ? std::wstring{} : initialDirectory.wstring();
    dialog.lpstrInitialDir = initialDirectoryText.empty()
        ? nullptr
        : initialDirectoryText.c_str();
    dialog.Flags = OFN_PATHMUSTEXIST | OFN_OVERWRITEPROMPT | OFN_HIDEREADONLY;

    if (!GetSaveFileNameW(&dialog)) {
        return false;
    }

    destination = path.data();
    return true;
}

bool chooseBatchFiles(
    HWND owner,
    std::vector<std::filesystem::path>& files) {

    files.clear();
    std::vector<wchar_t> selection(1'048'576, L'\0');

    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.lpstrFilter =
        L"Supported book files (*.txt;*.doc;*.docx;*.pdf;*.epub)\0"
        L"*.txt;*.doc;*.docx;*.pdf;*.epub\0"
        L"All files (*.*)\0*.*\0\0";
    dialog.lpstrFile = selection.data();
    dialog.nMaxFile = static_cast<DWORD>(selection.size());
    dialog.lpstrDefExt = L"txt";
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST |
        OFN_HIDEREADONLY | OFN_ALLOWMULTISELECT | OFN_EXPLORER;

    if (!GetOpenFileNameW(&dialog)) {
        return false;
    }

    const std::wstring first(selection.data());
    std::size_t offset = first.size() + 1U;
    if (selection[offset] == L'\0') {
        const std::filesystem::path single(first);
        if (spokenloom::documents::isSupportedDocument(single)) {
            files.push_back(single);
        }
    } else {
        const std::filesystem::path directory(first);
        while (offset < selection.size() && selection[offset] != L'\0') {
            const std::wstring filename(selection.data() + offset);
            if (filename.empty()) {
                break;
            }
            const auto candidate = directory / filename;
            if (spokenloom::documents::isSupportedDocument(candidate)) {
                files.push_back(candidate);
            }
            offset += filename.size() + 1U;
        }
    }

    return !files.empty();
}

void setProgressValue(int percentage) {
    if (g_progressBar == nullptr || !IsWindow(g_progressBar)) {
        return;
    }

    const int safePercentage = (std::clamp)(percentage, 0, 100);
    SendMessageW(g_progressBar, PBM_SETMARQUEE, FALSE, 0);
    SendMessageW(g_progressBar, PBM_SETRANGE32, 0, 100);
    SendMessageW(g_progressBar, PBM_SETPOS, safePercentage, 0);
    SendMessageW(g_progressBar, PBM_SETSTATE, PBST_NORMAL, 0);
    if (g_progressPercent != nullptr && IsWindow(g_progressPercent)) {
        const std::wstring percentText =
            std::to_wstring(safePercentage) + L"% complete";
        SetWindowTextW(g_progressPercent, percentText.c_str());
        NotifyWinEvent(
            EVENT_OBJECT_NAMECHANGE,
            g_progressPercent,
            OBJID_CLIENT,
            CHILDID_SELF);
    }
    NotifyWinEvent(
        EVENT_OBJECT_VALUECHANGE,
        g_progressBar,
        OBJID_CLIENT,
        CHILDID_SELF);
}

void startProgressIndicator() {
    g_lastAnnouncedProgress = -10;
    if (g_progressLabel != nullptr) {
        ShowWindow(g_progressLabel, SW_SHOW);
    }
    if (g_progressPercent != nullptr) {
        SetWindowTextW(g_progressPercent, L"0% complete");
        ShowWindow(g_progressPercent, SW_SHOW);
    }
    if (g_progressBar != nullptr) {
        ShowWindow(g_progressBar, SW_SHOW);
        SendMessageW(g_progressBar, PBM_SETRANGE32, 0, 100);
        SendMessageW(g_progressBar, PBM_SETPOS, 0, 0);
        SendMessageW(g_progressBar, PBM_SETSTATE, PBST_NORMAL, 0);
        SendMessageW(g_progressBar, PBM_SETMARQUEE, TRUE, 35);
        NotifyWinEvent(
            EVENT_OBJECT_VALUECHANGE,
            g_progressBar,
            OBJID_CLIENT,
            CHILDID_SELF);
    }
}

void setConversionControls(bool converting) {
    if (g_voiceCombo != nullptr) {
        EnableWindow(g_voiceCombo, converting ? FALSE : TRUE);
    }
    if (g_textEdit != nullptr) {
        EnableWindow(
            g_textEdit,
            !converting && g_showTextEditor ? TRUE : FALSE);
    }
    if (g_createButton != nullptr) {
        EnableWindow(g_createButton, converting ? FALSE : TRUE);
    }
    if (g_cancelButton != nullptr) {
        EnableWindow(g_cancelButton, converting ? TRUE : FALSE);
    }
}

void beginAudioConversion(HWND window) {
    if (g_isConverting) {
        return;
    }

    const int selectedItem = static_cast<int>(
        SendMessageW(g_voiceCombo, CB_GETCURSEL, 0, 0));

    if (selectedItem == CB_ERR) {
        MessageBoxW(window, L"Select an installed SAPI 5 voice first.",
                    L"Create audio", MB_OK | MB_ICONWARNING);
        SetFocus(g_voiceCombo);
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
                    L"Create audio", MB_OK | MB_ICONWARNING);
        return;
    }

    const auto selectedVoice = g_voices[static_cast<std::size_t>(voiceIndex)];
    if (selectedVoice.engine ==
        spokenloom::speech::SpeechEngineKind::WindowsOneCore) {
        MessageBoxW(
            window,
            L"Windows OneCore voices are discovered and listed, but their "
            L"synthesis provider is not enabled yet. Choose a SAPI 5 or "
            L"configured OpenAI-compatible voice.",
            L"OneCore voice",
            MB_OK | MB_ICONINFORMATION);
        return;
    }
    if (selectedVoice.engine ==
        spokenloom::speech::SpeechEngineKind::OpenAiCompatible &&
        !g_openAiCompatibleSpeech.enabled) {
        MessageBoxW(
            window,
            L"Configure and enable the OpenAI-compatible speech service first.",
            L"Speech service",
            MB_OK | MB_ICONWARNING);
        return;
    }

    const int textLength = GetWindowTextLengthW(g_textEdit);
    if (textLength <= 0) {
        MessageBoxW(
            window,
            g_showTextEditor
                ? L"Enter text or use File > Open book first."
                : L"Use File > Open book to load a text file first.",
            L"Create MP3",
            MB_OK | MB_ICONWARNING);
        SetFocus(g_showTextEditor ? g_textEdit : g_voiceCombo);
        return;
    }

    std::wstring text(static_cast<std::size_t>(textLength) + 1, L'\0');
    GetWindowTextW(g_textEdit, text.data(), textLength + 1);
    text.resize(static_cast<std::size_t>(textLength));

    const auto settings = g_settings;
    const int sapiRateAdjustment =
        spokenloom::speech::clampSapiRateAdjustment(g_sapiRateAdjustment);
    const auto openAiSpeechSettings = g_openAiCompatibleSpeech;
    std::wstring providerApiKey;
    if (selectedVoice.engine ==
        spokenloom::speech::SpeechEngineKind::OpenAiCompatible) {
        std::wstring credentialError;
        if (!spokenloom::app::loadSpeechApiKey(
                openAiSpeechSettings.baseUrl,
                providerApiKey,
                credentialError)) {
            MessageBoxW(
                window,
                credentialError.c_str(),
                L"Speech service credentials",
                MB_OK | MB_ICONERROR);
            return;
        }
    }
    std::wstring destination;
    if (!g_defaultOutputDirectory.empty()) {
        std::filesystem::path automaticDestination;
        std::string pathError;
        if (!buildUniqueOutputPath(
                std::filesystem::path(g_defaultOutputDirectory),
                suggestedAudioBaseName(g_currentSourcePath),
                settings.outputContainer,
                automaticDestination,
                pathError)) {
            MessageBoxW(
                window,
                utf8ToWide(pathError).c_str(),
                L"Default output folder",
                MB_OK | MB_ICONERROR);
            return;
        }
        destination = automaticDestination.wstring();
    } else if (!chooseAudioDestination(
            window,
            settings.outputContainer,
            suggestedAudioBaseName(g_currentSourcePath),
            g_currentSourcePath.parent_path(),
            destination)) {
        return;
    }

    if (g_worker.joinable()) {
        g_worker.join();
    }

    g_stopSource = std::stop_source{};
    const std::stop_token stopToken = g_stopSource.get_token();

    g_isConverting = true;
    setConversionControls(true);
    startProgressIndicator();
    if (g_cancelButton != nullptr) {
        SetFocus(g_cancelButton);
    }

    const std::wstring outputDescription =
        settings.outputContainer == spokenloom::audio::OutputContainer::OggOpus
            ? L"Ogg Opus"
            : L"MP3";
    setStatus(
        L"Conversion started. Use Cancel conversion to stop this job. "
        L"Generating speech and encoding " + outputDescription + L" with " +
        (selectedVoice.vendor.empty()
            ? selectedVoice.displayName
            : selectedVoice.vendor + L" — " + selectedVoice.displayName) +
        L". Progress will update as text segments are completed.");

    g_worker = std::thread(
        [window, selectedVoice, text = std::move(text),
         destination, settings, sapiRateAdjustment,
         openAiSpeechSettings, providerApiKey = std::move(providerApiKey),
         stopToken]() mutable {

            auto completion = std::make_unique<ConversionCompletion>();
            completion->destination = destination;
            spokenloom::audio::ConversionMetrics metrics{};
            const auto conversionStarted = std::chrono::steady_clock::now();
            const ProcessCpuSnapshot processCpuStarted = captureProcessCpu();

            std::string error;
            auto progress = [window](std::size_t completedCharacters,
                                     std::size_t totalCharacters) {
                if (totalCharacters == 0) {
                    return;
                }

                // Reserve the final five percent for encoder finalisation.
                const std::size_t progressValue =
                    (completedCharacters * 95U) / totalCharacters;
                PostMessageW(
                    window,
                    kConversionProgressMessage,
                    static_cast<WPARAM>((std::min)(
                        progressValue, std::size_t{95})),
                    0);
            };

            std::unique_ptr<spokenloom::speech::ISpeechProvider> provider;
            try {
                if (selectedVoice.engine ==
                    spokenloom::speech::SpeechEngineKind::Sapi5) {
                    provider = std::make_unique<
                        spokenloom::speech::Sapi5SpeechProvider>(selectedVoice);
                } else if (selectedVoice.engine ==
                           spokenloom::speech::SpeechEngineKind::OpenAiCompatible) {
                    provider = std::make_unique<
                        spokenloom::speech::OpenAiCompatibleSpeechProvider>(
                            openAiSpeechSettings,
                            std::move(providerApiKey));
                } else {
                    error = "The selected speech engine is not supported.";
                }

                if (provider != nullptr) {
                    if (settings.outputContainer ==
                        spokenloom::audio::OutputContainer::OggOpus) {
                        completion->success =
                            spokenloom::audio::createSpeechProviderOpus(
                                *provider,
                                text,
                                std::filesystem::path(destination),
                                settings,
                                sapiRateAdjustment,
                                stopToken,
                                progress,
                                error,
                                &metrics);
                    } else {
                        completion->success =
                            spokenloom::audio::createSpeechProviderMp3(
                                *provider,
                                text,
                                std::filesystem::path(destination),
                                settings,
                                sapiRateAdjustment,
                                stopToken,
                                progress,
                                error,
                                &metrics);
                    }
                }
            } catch (const std::exception& exception) {
                error = std::string("Speech provider setup or conversion raised an exception: ") +
                    exception.what();
            } catch (...) {
                error = "Speech provider setup or conversion raised an unknown exception.";
            }

            completion->performanceSummary = makePerformanceSummary(
                metrics,
                std::chrono::steady_clock::now() - conversionStarted,
                processCpuStarted,
                captureProcessCpu());

            completion->cancelled = !completion->success &&
                stopToken.stop_requested();

            if (completion->success) {
                completion->message =
                    L"Conversion complete. Your " +
                    (settings.outputContainer ==
                        spokenloom::audio::OutputContainer::OggOpus
                        ? std::wstring(L"Ogg Opus file")
                        : std::wstring(L"MP3 file")) +
                    L" has been saved to:\n" + destination +
                    completion->performanceSummary;
            } else if (completion->cancelled) {
                completion->message =
                    L"Conversion cancelled. The incomplete output file was removed." +
                    completion->performanceSummary;
            } else {
                completion->message =
                    L"Audio conversion failed: " + utf8ToWide(error) +
                    completion->performanceSummary;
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


void beginBatchConversion(HWND window) {
    if (g_isConverting) {
        return;
    }

    const int selectedItem = static_cast<int>(
        SendMessageW(g_voiceCombo, CB_GETCURSEL, 0, 0));
    if (selectedItem == CB_ERR) {
        MessageBoxW(
            window,
            L"Select an installed SAPI 5 voice before starting a batch.",
            L"Batch conversion",
            MB_OK | MB_ICONWARNING);
        SetFocus(g_voiceCombo);
        return;
    }

    const LRESULT voiceIndex = SendMessageW(
        g_voiceCombo,
        CB_GETITEMDATA,
        static_cast<WPARAM>(selectedItem),
        0);
    if (voiceIndex < 0 ||
        static_cast<std::size_t>(voiceIndex) >= g_voices.size()) {
        MessageBoxW(
            window,
            L"Refresh the speech voice list and try again.",
            L"Batch conversion",
            MB_OK | MB_ICONWARNING);
        return;
    }

    const auto selectedVoice = g_voices[static_cast<std::size_t>(voiceIndex)];
    if (selectedVoice.engine ==
        spokenloom::speech::SpeechEngineKind::WindowsOneCore) {
        MessageBoxW(
            window,
            L"Windows OneCore voice synthesis is not enabled yet. Choose SAPI 5 "
            L"or a configured OpenAI-compatible voice for batch conversion.",
            L"Batch conversion",
            MB_OK | MB_ICONINFORMATION);
        return;
    }
    if (selectedVoice.engine ==
        spokenloom::speech::SpeechEngineKind::OpenAiCompatible &&
        !g_openAiCompatibleSpeech.enabled) {
        MessageBoxW(
            window,
            L"Configure and enable the OpenAI-compatible speech service first.",
            L"Speech service",
            MB_OK | MB_ICONWARNING);
        return;
    }

    std::vector<std::filesystem::path> files;
    if (!chooseBatchFiles(window, files)) {
        return;
    }

    if (g_worker.joinable()) {
        g_worker.join();
    }

    const auto settings = g_settings;
    const int sapiRateAdjustment =
        spokenloom::speech::clampSapiRateAdjustment(g_sapiRateAdjustment);
    const auto openAiSpeechSettings = g_openAiCompatibleSpeech;
    std::wstring batchApiKey;
    if (selectedVoice.engine ==
        spokenloom::speech::SpeechEngineKind::OpenAiCompatible) {
        std::wstring credentialError;
        if (!spokenloom::app::loadSpeechApiKey(
                openAiSpeechSettings.baseUrl,
                batchApiKey,
                credentialError)) {
            MessageBoxW(
                window,
                credentialError.c_str(),
                L"Speech service credentials",
                MB_OK | MB_ICONERROR);
            return;
        }
    }
    const std::wstring defaultOutputDirectory = g_defaultOutputDirectory;
    g_stopSource = std::stop_source{};
    const std::stop_token stopToken = g_stopSource.get_token();

    g_isConverting = true;
    g_batchCurrentIndex = 0;
    g_batchTotal = files.size();
    g_batchCurrentName.clear();
    setConversionControls(true);
    startProgressIndicator();
    if (g_cancelButton != nullptr) {
        SetFocus(g_cancelButton);
    }

    setStatus(
        L"Batch queued: " + std::to_wstring(files.size()) +
        L" books. Use Cancel conversion at any time to stop after the current speech segment. "
        L"Spokenloom will convert them one at a time using " +
        voiceLabel(selectedVoice) + L".");

    g_worker = std::thread(
        [window,
         files = std::move(files),
         selectedVoice,
         settings,
         sapiRateAdjustment,
         openAiSpeechSettings,
         batchApiKey = std::move(batchApiKey),
         defaultOutputDirectory,
         stopToken]() mutable {

            auto completion = std::make_unique<ConversionCompletion>();
            completion->batch = true;
            spokenloom::audio::ConversionMetrics totalMetrics{};
            const auto batchStarted = std::chrono::steady_clock::now();
            const ProcessCpuSnapshot processCpuStarted = captureProcessCpu();

            std::wstring failureDetails;
            constexpr std::size_t maximumReportedFailures = 12;
            std::unique_ptr<spokenloom::speech::ISpeechProvider> provider;
            std::string providerSetupError;
            try {
                if (selectedVoice.engine ==
                    spokenloom::speech::SpeechEngineKind::Sapi5) {
                    provider = std::make_unique<
                        spokenloom::speech::Sapi5SpeechProvider>(selectedVoice);
                } else if (selectedVoice.engine ==
                           spokenloom::speech::SpeechEngineKind::OpenAiCompatible) {
                    provider = std::make_unique<
                        spokenloom::speech::OpenAiCompatibleSpeechProvider>(
                            openAiSpeechSettings,
                            std::move(batchApiKey));
                } else {
                    providerSetupError = "The selected speech engine is not supported.";
                }
            } catch (const std::exception& exception) {
                providerSetupError =
                    std::string("Speech provider setup raised an exception: ") +
                    exception.what();
            } catch (...) {
                providerSetupError =
                    "Speech provider setup raised an unknown exception.";
            }

            for (std::size_t index = 0; index < files.size(); ++index) {
                if (stopToken.stop_requested()) {
                    completion->cancelled = true;
                    break;
                }

                const std::filesystem::path& sourcePath = files[index];
                const std::wstring sourceName = sourcePath.filename().wstring();

                auto* started = new BatchItemStarted{
                    index + 1U,
                    files.size(),
                    sourceName
                };
                if (!PostMessageW(
                        window,
                        kBatchItemStartedMessage,
                        0,
                        reinterpret_cast<LPARAM>(started))) {
                    delete started;
                }

                auto recordFailure = [&](const std::wstring& reason) {
                    ++completion->failed;
                    if (completion->failed <= maximumReportedFailures) {
                        failureDetails += L"\n\n" + sourceName + L": " + reason;
                    }
                };

                std::wstring documentText;
                std::string importError;
                bool imported = false;
                try {
                    imported = spokenloom::documents::readDocumentText(
                        sourcePath,
                        documentText,
                        importError);
                } catch (const std::exception& exception) {
                    importError = std::string(
                        "Document import raised an exception: ") + exception.what();
                } catch (...) {
                    importError = "Document import raised an unknown exception.";
                }

                if (!provider) {
                    recordFailure(utf8ToWide(providerSetupError.empty()
                        ? "Speech provider could not be created."
                        : providerSetupError));
                } else if (!imported) {
                    recordFailure(utf8ToWide(importError));
                } else if (documentText.empty()) {
                    recordFailure(L"The document did not contain any readable text.");
                } else {
                    const std::filesystem::path outputDirectory =
                        defaultOutputDirectory.empty()
                            ? sourcePath.parent_path()
                            : std::filesystem::path(defaultOutputDirectory);

                    std::filesystem::path destinationPath;
                    std::string pathError;
                    if (!buildUniqueOutputPath(
                            outputDirectory,
                            suggestedAudioBaseName(sourcePath),
                            settings.outputContainer,
                            destinationPath,
                            pathError)) {
                        recordFailure(utf8ToWide(pathError));
                    } else {
                        auto progress = [window, index, total = files.size()](
                                            std::size_t completedCharacters,
                                            std::size_t totalCharacters) {
                            if (total == 0 || totalCharacters == 0) {
                                return;
                            }

                            const std::size_t withinItem =
                                (std::min)(completedCharacters * 100U / totalCharacters,
                                           std::size_t{99});
                            const std::size_t batchPosition =
                                index * 100U + withinItem;
                            const std::size_t percentage =
                                (batchPosition * 95U) / (total * 100U);

                            PostMessageW(
                                window,
                                kBatchProgressMessage,
                                static_cast<WPARAM>((std::min)(
                                    percentage, std::size_t{95})),
                                0);
                        };

                        std::string conversionError;
                        bool converted = false;
                        spokenloom::audio::ConversionMetrics fileMetrics{};
                        try {
                            if (settings.outputContainer ==
                                spokenloom::audio::OutputContainer::OggOpus) {
                                converted = spokenloom::audio::createSpeechProviderOpus(
                                    *provider,
                                    documentText,
                                    destinationPath,
                                    settings,
                                    sapiRateAdjustment,
                                    stopToken,
                                    progress,
                                    conversionError,
                                    &fileMetrics);
                            } else {
                                converted = spokenloom::audio::createSpeechProviderMp3(
                                    *provider,
                                    documentText,
                                    destinationPath,
                                    settings,
                                    sapiRateAdjustment,
                                    stopToken,
                                    progress,
                                    conversionError,
                                    &fileMetrics);
                            }
                        } catch (const std::exception& exception) {
                            conversionError = std::string(
                                "Speech conversion raised an exception: ") +
                                exception.what();
                        } catch (...) {
                            conversionError =
                                "Speech conversion raised an unknown exception.";
                        }

                        totalMetrics.speechAndPcmPreparation +=
                            fileMetrics.speechAndPcmPreparation;
                        totalMetrics.encoderWrite += fileMetrics.encoderWrite;
                        totalMetrics.encoderFinalisation +=
                            fileMetrics.encoderFinalisation;

                        if (converted) {
                            ++completion->succeeded;
                        } else if (stopToken.stop_requested()) {
                            completion->cancelled = true;
                            break;
                        } else {
                            recordFailure(utf8ToWide(conversionError));
                        }
                    }
                }

                const std::size_t completedItems = index + 1U;
                const std::size_t overall =
                    (completedItems * 95U) / files.size();
                PostMessageW(
                    window,
                    kBatchProgressMessage,
                    static_cast<WPARAM>((std::min)(overall, std::size_t{95})),
                    0);

                if (stopToken.stop_requested()) {
                    completion->cancelled = true;
                    break;
                }
            }

            completion->cancelled =
                completion->cancelled || stopToken.stop_requested();
            completion->success = true;
            completion->performanceSummary = makePerformanceSummary(
                totalMetrics,
                std::chrono::steady_clock::now() - batchStarted,
                processCpuStarted,
                captureProcessCpu());

            std::wstring summary =
                L"Batch conversion finished.\n\nSucceeded: " +
                std::to_wstring(completion->succeeded) +
                L"\nFailed: " + std::to_wstring(completion->failed);

            if (completion->cancelled) {
                summary += L"\n\nThe batch was cancelled. Completed files have been kept; "
                           L"the file being generated was removed.";
            } else if (completion->failed == 0) {
                summary += L"\n\nAll selected books were converted successfully.";
            } else {
                summary += L"\n\nFailed files were skipped so the remaining books could continue.";
            }

            if (!failureDetails.empty()) {
                summary += L"\n\nFailure details:";
                summary += failureDetails;
                if (completion->failed > maximumReportedFailures) {
                    summary += L"\n\nAdditional failures: " +
                        std::to_wstring(
                            completion->failed - maximumReportedFailures);
                }
            }

            summary += completion->performanceSummary;
            completion->message = std::move(summary);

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

INT_PTR CALLBACK mainContentDialogProcedure(
    HWND dialog,
    UINT message,
    WPARAM wParam,
    LPARAM lParam) {

    switch (message) {
    case WM_INITDIALOG:
        g_voiceLabel = GetDlgItem(dialog, IDC_SPEECH_VOICE_LABEL);
        g_voiceCombo = GetDlgItem(dialog, IDC_SPEECH_VOICE_COMBO);
        g_textLabel = GetDlgItem(dialog, IDC_TEXT_LABEL);
        g_textEdit = GetDlgItem(dialog, IDC_TEXT_EDIT);
        g_textModeHelp = GetDlgItem(dialog, IDC_TEXT_MODE_HELP);
        g_createButton = GetDlgItem(dialog, IDC_CREATE_MP3);
        g_cancelButton = GetDlgItem(dialog, IDC_CANCEL_CONVERSION);
        g_statusText = GetDlgItem(dialog, IDC_STATUS_TEXT);
        g_progressLabel = GetDlgItem(dialog, IDC_PROGRESS_LABEL);
        g_progressBar = GetDlgItem(dialog, IDC_CONVERSION_PROGRESS);
        g_progressPercent = GetDlgItem(dialog, IDC_PROGRESS_PERCENT);

        // Expose the changing status as a polite UI Automation live region
        // so NVDA announces useful updates instead of only beeping.
        (void)g_statusAnnouncer.attach(g_statusText);

        if (g_voiceLabel == nullptr || g_voiceCombo == nullptr ||
            g_textLabel == nullptr || g_textEdit == nullptr ||
            g_textModeHelp == nullptr || g_createButton == nullptr ||
            g_cancelButton == nullptr || g_statusText == nullptr ||
            g_progressLabel == nullptr || g_progressBar == nullptr ||
            g_progressPercent == nullptr) {
            return FALSE;
        }

        EnableWindow(g_cancelButton, FALSE);
        ShowWindow(g_progressLabel, SW_HIDE);
        ShowWindow(g_progressBar, SW_HIDE);
        ShowWindow(g_progressPercent, SW_HIDE);
        SendMessageW(g_progressBar, PBM_SETRANGE32, 0, 100);
        SendMessageW(g_progressBar, PBM_SETPOS, 0, 0);
        refreshVoices();

        // The voice selector is the first tab stop in the dialog template.
        // Returning TRUE lets Windows set initial focus there.
        return TRUE;

    case WM_SETFOCUS:
        focusMainEntryPoint();
        return TRUE;

    case WM_SIZE:
        layoutMainDialog(dialog);
        return TRUE;

    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDC_SPEECH_VOICE_COMBO:
            if (HIWORD(wParam) == CBN_SELCHANGE) {
                const int selected = static_cast<int>(
                    SendMessageW(g_voiceCombo, CB_GETCURSEL, 0, 0));
                if (selected != CB_ERR) {
                    const LRESULT index = SendMessageW(
                        g_voiceCombo, CB_GETITEMDATA,
                        static_cast<WPARAM>(selected), 0);
                    if (index >= 0 &&
                        static_cast<std::size_t>(index) < g_voices.size()) {
                        const auto& selectedVoice =
                            g_voices[static_cast<std::size_t>(index)];
                        g_preferredVoiceEngine = selectedVoice.engine;
                        g_preferredVoiceId = selectedVoice.id;
                        std::wstring preferenceError;
                        std::wstring status =
                            L"Selected speech voice: " +
                            voiceLabel(selectedVoice) + L".";
                        if (!saveCurrentPreferences(preferenceError)) {
                            status += L" The selection is active for this session, "
                                L"but could not be saved: " + preferenceError;
                        }
                        setStatus(status);
                    }
                }
            }
            return TRUE;

        case IDC_CREATE_MP3:
        case IDC_CANCEL_CONVERSION:
            // Keep command handling in the top-level frame, while the
            // controls remain genuine dialog children for accessibility.
            SendMessageW(GetParent(dialog), WM_COMMAND, wParam, lParam);
            return TRUE;

        default:
            break;
        }
        break;

    default:
        break;
    }

    return FALSE;
}

LRESULT CALLBACK mainWindowProcedure(
    HWND window,
    UINT message,
    WPARAM wParam,
    LPARAM lParam) {

    switch (message) {
    case WM_CREATE: {
        g_mainDialog = CreateDialogParamW(
            g_instance,
            MAKEINTRESOURCEW(IDD_MAIN_CONTENT),
            window,
            mainContentDialogProcedure,
            0);

        if (g_mainDialog == nullptr) {
            return -1;
        }

        applyTextEditorVisibility();

        RECT client{};
        GetClientRect(window, &client);
        MoveWindow(
            g_mainDialog,
            0,
            0,
            (std::max)(1L, client.right - client.left),
            (std::max)(1L, client.bottom - client.top),
            TRUE);
        return 0;
    }

    case WM_SIZE:
        if (g_mainDialog != nullptr) {
            MoveWindow(
                g_mainDialog,
                0,
                0,
                (std::max)(1, static_cast<int>(LOWORD(lParam))),
                (std::max)(1, static_cast<int>(HIWORD(lParam))),
                TRUE);
        }
        return 0;

    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDM_FILE_OPEN_TEXT:
            if (!g_isConverting) {
                openTextFile(window);
            }
            return 0;

        case IDM_FILE_BATCH_CONVERT:
            if (!g_isConverting) {
                beginBatchConversion(window);
            }
            return 0;

        case IDM_FILE_REFRESH_VOICES:
            if (!g_isConverting) {
                refreshVoices();
            }
            return 0;

        case IDM_FILE_CONFIGURE_SPEECH_SERVICE:
            if (!g_isConverting) {
                std::wstring dialogError;
                const INT_PTR result =
                    spokenloom::app::showSpeechServiceDialog(
                        g_instance,
                        window,
                        g_openAiCompatibleSpeech,
                        dialogError);
                if (result == IDOK) {
                    std::wstring preferenceError;
                    const bool preferencesSaved =
                        saveCurrentPreferences(preferenceError);
                    refreshVoices();
                    std::wstring status =
                        g_openAiCompatibleSpeech.enabled
                            ? L"OpenAI-compatible speech is enabled. Choose its model and voice in the speech voice list."
                            : L"OpenAI-compatible speech is disabled.";
                    if (!preferencesSaved) {
                        status += L" The settings are active for this session but could not be saved: " +
                            preferenceError;
                        MessageBoxW(
                            window,
                            preferenceError.c_str(),
                            L"Could not save speech service settings",
                            MB_OK | MB_ICONWARNING);
                    }
                    setStatus(status);
                } else if (!dialogError.empty()) {
                    setStatus(dialogError);
                }
            }
            return 0;

        case IDM_FILE_OPTIONS:
            if (!g_isConverting) {
                const INT_PTR result = spokenloom::app::showOptionsDialog(
                    g_instance,
                    window,
                    g_settings,
                    g_showTextEditor,
                    g_defaultOutputDirectory,
                    g_sapiRateAdjustment);
                if (result == IDOK) {
                    std::wstring preferenceError;
                    const bool preferencesSaved =
                        saveCurrentPreferences(preferenceError);
                    applyTextEditorVisibility();

                    std::wstring status =
                        L"Output settings: " +
                        (g_settings.outputContainer ==
                            spokenloom::audio::OutputContainer::OggOpus
                            ? std::wstring(L"Ogg Opus")
                            : std::wstring(L"MP3")) +
                        L", " + channelName(g_settings.outputChannels) +
                        L", " + std::to_wstring(g_settings.outputSampleRateHz) +
                        L" Hz, " + std::to_wstring(g_settings.targetBitrateBps) +
                        L" bits per second. SAPI speaking rate: " +
                        std::to_wstring(g_sapiRateAdjustment) +
                        L" (0 is normal). Default output folder: " +
                        (g_defaultOutputDirectory.empty()
                            ? std::wstring(L"not set; choose a location for each single conversion")
                            : g_defaultOutputDirectory) +
                        L". Text editor " +
                        (g_showTextEditor ? L"shown." :
                            L"hidden; use File > Open book to load a book.");
                    if (!preferencesSaved) {
                        status += L" Settings are active for this session, "
                            L"but could not be saved: " + preferenceError;
                        MessageBoxW(
                            window,
                            preferenceError.c_str(),
                            L"Could not save preferences",
                            MB_OK | MB_ICONWARNING);
                    }
                    setStatus(status);
                }
            }
            return 0;

        case IDC_CREATE_MP3:
            beginAudioConversion(window);
            return 0;

        case IDC_CANCEL_CONVERSION:
            if (g_isConverting) {
                g_stopSource.request_stop();
                setStatus(
                    L"Cancellation requested. The current speech segment will "
                    L"finish before the incomplete audio output is removed.");
            }
            return 0;

        case IDM_FILE_EXIT:
            SendMessageW(window, WM_CLOSE, 0, 0);
            return 0;

        case IDM_HELP_THIRD_PARTY_NOTICES:
            spokenloom::app::showThirdPartyNoticesDialog(
                g_instance,
                window);
            focusMainEntryPoint();
            return 0;

        default:
            break;
        }
        break;

    case kBatchItemStartedMessage: {
        std::unique_ptr<BatchItemStarted> item(
            reinterpret_cast<BatchItemStarted*>(lParam));
        if (item) {
            g_batchCurrentIndex = item->index;
            g_batchTotal = item->total;
            g_batchCurrentName = item->name;
            setStatus(
                L"Batch conversion: book " +
                std::to_wstring(item->index) + L" of " +
                std::to_wstring(item->total) + L": " + item->name);
        }
        return 0;
    }

    case kBatchProgressMessage: {
        const int progress = static_cast<int>(wParam);
        setProgressValue(progress);
        if (progress >= g_lastAnnouncedProgress + 10 || progress == 95) {
            g_lastAnnouncedProgress = progress;
            setStatus(
                L"Batch conversion: " + std::to_wstring(progress) +
                L" percent complete. Book " +
                std::to_wstring(g_batchCurrentIndex) + L" of " +
                std::to_wstring(g_batchTotal) + L": " +
                g_batchCurrentName);
        }
        return 0;
    }

    case kConversionProgressMessage: {
        const int progress = static_cast<int>(wParam);
        setProgressValue(progress);

        // Announce useful ten-percent milestones instead of flooding NVDA
        // with a status event for every completed SAPI text segment.
        if (progress >= g_lastAnnouncedProgress + 10 || progress == 95) {
            g_lastAnnouncedProgress = progress;
            setStatus(
                L"Generating speech and encoding audio: " +
                std::to_wstring(progress) + L" percent complete.");
        }
        return 0;
    }

    case kConversionFinishedMessage: {
        std::unique_ptr<ConversionCompletion> completion(
            reinterpret_cast<ConversionCompletion*>(lParam));

        if (g_worker.joinable()) {
            g_worker.join();
        }

        g_isConverting = false;
        setConversionControls(false);

        if (completion->batch) {
            if (!completion->cancelled) {
                setProgressValue(100);
            } else if (g_progressBar != nullptr) {
                SendMessageW(g_progressBar, PBM_SETMARQUEE, FALSE, 0);
                SendMessageW(g_progressBar, PBM_SETSTATE, PBST_PAUSED, 0);
                NotifyWinEvent(
                    EVENT_OBJECT_VALUECHANGE,
                    g_progressBar,
                    OBJID_CLIENT,
                    CHILDID_SELF);
            }

            setStatus(completion->message);
            MessageBoxW(
                window,
                completion->message.c_str(),
                completion->cancelled || completion->failed > 0
                    ? L"Batch conversion finished with issues"
                    : L"Batch conversion complete",
                MB_OK | (completion->cancelled || completion->failed > 0
                    ? MB_ICONWARNING
                    : MB_ICONINFORMATION));
            focusMainEntryPoint();
            return 0;
        }

        if (completion->success) {
            setProgressValue(100);
            setStatus(
                L"Conversion complete. Audio saved to: " +
                completion->destination);
            MessageBoxW(
                window,
                completion->message.c_str(),
                L"Conversion complete",
                MB_OK | MB_ICONINFORMATION);
        } else {
            if (g_progressBar != nullptr) {
                SendMessageW(g_progressBar, PBM_SETMARQUEE, FALSE, 0);
                SendMessageW(
                    g_progressBar,
                    PBM_SETSTATE,
                    completion->cancelled ? PBST_PAUSED : PBST_ERROR,
                    0);
                NotifyWinEvent(
                    EVENT_OBJECT_VALUECHANGE,
                    g_progressBar,
                    OBJID_CLIENT,
                    CHILDID_SELF);
            }
            setStatus(completion->message);
            if (!completion->cancelled) {
                MessageBoxW(
                    window,
                    completion->message.c_str(),
                    L"Audio conversion failed",
                    MB_OK | MB_ICONERROR);
            }
        }

        // The completion MessageBox can return focus to the Cancel button,
        // which has just been disabled. Move focus back inside the modeless
        // dialog so IsDialogMessage continues to process Tab and Shift+Tab.
        focusMainEntryPoint();
        return 0;
    }

    case WM_ACTIVATE:
        if (LOWORD(wParam) != WA_INACTIVE) {
            const HWND currentFocus = GetFocus();
            if (currentFocus == window ||
                currentFocus == g_mainDialog ||
                currentFocus == nullptr) {
                focusMainEntryPoint();
            }
        }
        break;

    case WM_CLOSE:
        if (g_isConverting) {
            // Treat a close request during conversion as Cancel, but keep the
            // main window open. The user can close it again once cancellation
            // has completed; an accidental close must not discard the screen.
            g_stopSource.request_stop();
            setStatus(
                L"Cancellation requested. Spokenloom will remain open after "
                L"the current speech segment stops and the incomplete output "
                L"is removed.");
            return 0;
        }
        DestroyWindow(window);
        return 0;

    case WM_DESTROY:
        g_mainDialog = nullptr;
        g_progressBar = nullptr;
        g_progressLabel = nullptr;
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
    loadSavedPreferences();

    INITCOMMONCONTROLSEX commonControls{};
    commonControls.dwSize = sizeof(commonControls);
    commonControls.dwICC = ICC_PROGRESS_CLASS;
    if (!InitCommonControlsEx(&commonControls)) {
        MessageBoxW(
            nullptr,
            L"Spokenloom could not initialize the Windows progress-bar control.",
            L"Spokenloom",
            MB_OK | MB_ICONERROR);
        winrt::uninit_apartment();
        return 1;
    }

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
        if (accelerators != nullptr &&
            TranslateAcceleratorW(window, accelerators, &message)) {
            continue;
        }

        // The main content is a modeless child dialog. Let the dialog
        // manager provide native Tab, Shift+Tab, mnemonic and focus handling.
        if (g_mainDialog != nullptr &&
            IsDialogMessageW(g_mainDialog, &message)) {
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
