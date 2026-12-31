#include "OptionsDialog.h"

#include "resource.h"
#include "../speech/SapiRateAdjustment.h"

#include <shlobj.h>
#include <commctrl.h>

#include <algorithm>
#include <filesystem>
#include <vector>

namespace spokenloom::app {
namespace {

struct OptionsDialogContext {
    audio::EncoderSettings* settings;
    bool* showTextEditor;
    std::wstring* defaultOutputDirectory;
    int* sapiRateAdjustment;
};

INT_PTR CALLBACK optionsDialogProcedure(
    HWND dialog,
    UINT message,
    WPARAM wParam,
    LPARAM lParam) {

    auto* context = reinterpret_cast<OptionsDialogContext*>(
        GetWindowLongPtrW(dialog, DWLP_USER));

    switch (message) {
    case WM_INITDIALOG: {
        context = reinterpret_cast<OptionsDialogContext*>(lParam);
        SetWindowLongPtrW(
            dialog,
            DWLP_USER,
            reinterpret_cast<LONG_PTR>(context));

        if (context == nullptr || context->settings == nullptr ||
            context->showTextEditor == nullptr ||
            context->defaultOutputDirectory == nullptr ||
            context->sapiRateAdjustment == nullptr) {
            return FALSE;
        }

        const auto& settings = *context->settings;
        const HWND format = GetDlgItem(dialog, IDC_OUTPUT_FORMAT);
        SendMessageW(format, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"MP3"));
        SendMessageW(format, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Ogg Opus (.opus)"));
        SendMessageW(
            format,
            CB_SETCURSEL,
            settings.outputContainer == audio::OutputContainer::OggOpus ? 1 : 0,
            0);

        const HWND channels = GetDlgItem(dialog, IDC_OUTPUT_CHANNELS);
        SendMessageW(channels, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Mono"));
        SendMessageW(channels, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Stereo"));
        SendMessageW(
            channels,
            CB_SETCURSEL,
            settings.outputChannels == audio::ChannelLayout::Stereo ? 1 : 0,
            0);

        SetDlgItemInt(
            dialog,
            IDC_OUTPUT_SAMPLE_RATE,
            settings.outputSampleRateHz,
            FALSE);
        SetDlgItemInt(
            dialog,
            IDC_OUTPUT_BITRATE,
            settings.targetBitrateBps,
            FALSE);

        SetDlgItemTextW(
            dialog,
            IDC_DEFAULT_OUTPUT_DIRECTORY,
            context->defaultOutputDirectory->c_str());

        const HWND rateSlider = GetDlgItem(dialog, IDC_SAPI_RATE_SLIDER);
        if (rateSlider == nullptr) {
            return FALSE;
        }
        SendMessageW(
            rateSlider,
            TBM_SETRANGE,
            TRUE,
            MAKELPARAM(-10, 10));
        SendMessageW(rateSlider, TBM_SETTICFREQ, 2, 0);
        SendMessageW(rateSlider, TBM_SETPAGESIZE, 0, 2);
        const int initialRate = spokenloom::speech::clampSapiRateAdjustment(
            *context->sapiRateAdjustment);
        SendMessageW(rateSlider, TBM_SETPOS, TRUE, initialRate);
        const std::wstring initialRateText =
            std::to_wstring(initialRate) +
            (initialRate == 0 ? L" (normal)" :
                initialRate < 0 ? L" (slower)" : L" (faster)");
        SetDlgItemTextW(
            dialog,
            IDC_SAPI_RATE_VALUE,
            initialRateText.c_str());

        CheckDlgButton(
            dialog,
            IDC_SHOW_TEXT_EDITOR,
            *context->showTextEditor ? BST_CHECKED : BST_UNCHECKED);

        return TRUE;
    }

    case WM_HSCROLL:
        if (reinterpret_cast<HWND>(lParam) ==
            GetDlgItem(dialog, IDC_SAPI_RATE_SLIDER)) {
            const int rate = static_cast<int>(SendDlgItemMessageW(
                dialog, IDC_SAPI_RATE_SLIDER, TBM_GETPOS, 0, 0));
            const std::wstring rateText =
                std::to_wstring(rate) +
                (rate == 0 ? L" (normal)" :
                    rate < 0 ? L" (slower)" : L" (faster)");
            SetDlgItemTextW(dialog, IDC_SAPI_RATE_VALUE, rateText.c_str());
            return TRUE;
        }
        break;

    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDC_BROWSE_OUTPUT_DIRECTORY: {
            std::vector<wchar_t> displayName(MAX_PATH + 1U, L'\0');
            BROWSEINFOW browse{};
            browse.hwndOwner = dialog;
            browse.pszDisplayName = displayName.data();
            browse.lpszTitle = L"Choose the default folder for converted audiobooks";
            browse.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_EDITBOX;

            PIDLIST_ABSOLUTE selectedFolder = SHBrowseForFolderW(&browse);
            if (selectedFolder != nullptr) {
                std::vector<wchar_t> selectedPath(32'768, L'\0');
                if (SHGetPathFromIDListW(selectedFolder, selectedPath.data())) {
                    SetDlgItemTextW(
                        dialog,
                        IDC_DEFAULT_OUTPUT_DIRECTORY,
                        selectedPath.data());
                }
                CoTaskMemFree(selectedFolder);
            }
            return TRUE;
        }

        case IDOK: {
            if (context == nullptr || context->settings == nullptr ||
                context->showTextEditor == nullptr ||
                context->defaultOutputDirectory == nullptr ||
            context->sapiRateAdjustment == nullptr) {
                EndDialog(dialog, IDCANCEL);
                return TRUE;
            }

            BOOL sampleRateTranslated = FALSE;
            const UINT sampleRate = GetDlgItemInt(
                dialog,
                IDC_OUTPUT_SAMPLE_RATE,
                &sampleRateTranslated,
                FALSE);

            if (!sampleRateTranslated || sampleRate == 0) {
                MessageBoxW(
                    dialog,
                    L"Enter a positive sample rate in hertz.",
                    L"Invalid sample rate",
                    MB_OK | MB_ICONWARNING);
                SetFocus(GetDlgItem(dialog, IDC_OUTPUT_SAMPLE_RATE));
                return TRUE;
            }

            const LRESULT selectedFormat = SendDlgItemMessageW(
                dialog,
                IDC_OUTPUT_FORMAT,
                CB_GETCURSEL,
                0,
                0);
            if (selectedFormat == CB_ERR) {
                MessageBoxW(
                    dialog,
                    L"Choose MP3 or Ogg Opus.",
                    L"Output format",
                    MB_OK | MB_ICONWARNING);
                SetFocus(GetDlgItem(dialog, IDC_OUTPUT_FORMAT));
                return TRUE;
            }

            const bool opus = selectedFormat == 1;
            const bool supportedSampleRate = opus
                ? (sampleRate == 8'000 || sampleRate == 12'000 ||
                   sampleRate == 16'000 || sampleRate == 24'000 ||
                   sampleRate == 48'000)
                : (sampleRate == 32'000 || sampleRate == 44'100 ||
                   sampleRate == 48'000);
            if (!supportedSampleRate) {
                MessageBoxW(
                    dialog,
                    opus
                        ? L"Opus accepts 8000, 12000, 16000, 24000, or 48000 Hz."
                        : L"The Windows MP3 encoder accepts 32000, 44100, or 48000 Hz.",
                    L"Unsupported sample rate",
                    MB_OK | MB_ICONWARNING);
                SetFocus(GetDlgItem(dialog, IDC_OUTPUT_SAMPLE_RATE));
                return TRUE;
            }

            BOOL bitrateTranslated = FALSE;
            const UINT bitrate = GetDlgItemInt(
                dialog,
                IDC_OUTPUT_BITRATE,
                &bitrateTranslated,
                FALSE);

            if (!bitrateTranslated || bitrate == 0) {
                MessageBoxW(
                    dialog,
                    L"Enter a positive target bitrate in bits per second.",
                    L"Invalid bitrate",
                    MB_OK | MB_ICONWARNING);
                SetFocus(GetDlgItem(dialog, IDC_OUTPUT_BITRATE));
                return TRUE;
            }

            if ((opus && (bitrate < 500U || bitrate > 512'000U)) ||
                (!opus && (bitrate < 32'000U || bitrate > 320'000U))) {
                MessageBoxW(
                    dialog,
                    opus
                        ? L"Opus bitrate must be between 500 and 512000 bits per second."
                        : L"MP3 bitrate must be between 32000 and 320000 bits per second. "
                          L"The installed Windows encoder may support only specific standard values.",
                    L"Unsupported bitrate",
                    MB_OK | MB_ICONWARNING);
                SetFocus(GetDlgItem(dialog, IDC_OUTPUT_BITRATE));
                return TRUE;
            }

            const LRESULT selectedChannel = SendDlgItemMessageW(
                dialog,
                IDC_OUTPUT_CHANNELS,
                CB_GETCURSEL,
                0,
                0);

            if (selectedChannel == CB_ERR) {
                MessageBoxW(
                    dialog,
                    L"Choose Mono or Stereo.",
                    L"Output channels",
                    MB_OK | MB_ICONWARNING);
                SetFocus(GetDlgItem(dialog, IDC_OUTPUT_CHANNELS));
                return TRUE;
            }

            const int outputDirectoryLength =
                GetWindowTextLengthW(GetDlgItem(dialog, IDC_DEFAULT_OUTPUT_DIRECTORY));
            std::wstring outputDirectory(
                static_cast<std::size_t>((std::max)(0, outputDirectoryLength)) + 1U,
                L'\0');
            if (outputDirectoryLength > 0) {
                GetDlgItemTextW(
                    dialog,
                    IDC_DEFAULT_OUTPUT_DIRECTORY,
                    outputDirectory.data(),
                    outputDirectoryLength + 1);
            }
            outputDirectory.resize(
                static_cast<std::size_t>((std::max)(0, outputDirectoryLength)));
            while (!outputDirectory.empty() &&
                   (outputDirectory.back() == L' ' ||
                    outputDirectory.back() == L'\t')) {
                outputDirectory.pop_back();
            }
            while (!outputDirectory.empty() &&
                   (outputDirectory.front() == L' ' ||
                    outputDirectory.front() == L'\t')) {
                outputDirectory.erase(outputDirectory.begin());
            }

            if (!outputDirectory.empty()) {
                std::error_code directoryError;
                if (!std::filesystem::is_directory(
                        std::filesystem::path(outputDirectory),
                        directoryError) || directoryError) {
                    MessageBoxW(
                        dialog,
                        L"The default output folder must be an existing folder. "
                        L"Use Browse to select one, or leave the field empty to choose a location for each single conversion.",
                        L"Invalid output folder",
                        MB_OK | MB_ICONWARNING);
                    SetFocus(GetDlgItem(dialog, IDC_DEFAULT_OUTPUT_DIRECTORY));
                    return TRUE;
                }
            }

            *context->defaultOutputDirectory = std::move(outputDirectory);

            context->settings->outputContainer = opus
                ? audio::OutputContainer::OggOpus
                : audio::OutputContainer::Mp3;
            context->settings->outputChannels = selectedChannel == 1
                ? audio::ChannelLayout::Stereo
                : audio::ChannelLayout::Mono;
            context->settings->outputSampleRateHz = sampleRate;
            context->settings->targetBitrateBps = bitrate;
            *context->showTextEditor =
                IsDlgButtonChecked(dialog, IDC_SHOW_TEXT_EDITOR) == BST_CHECKED;

            *context->sapiRateAdjustment =
                spokenloom::speech::clampSapiRateAdjustment(
                    static_cast<int>(SendDlgItemMessageW(
                        dialog, IDC_SAPI_RATE_SLIDER, TBM_GETPOS, 0, 0)));

            EndDialog(dialog, IDOK);
            return TRUE;
        }

        case IDCANCEL:
            EndDialog(dialog, IDCANCEL);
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

} // namespace

INT_PTR showOptionsDialog(
    HINSTANCE instance,
    HWND owner,
    audio::EncoderSettings& settings,
    bool& showTextEditor,
    std::wstring& defaultOutputDirectory,
    int& sapiRateAdjustment) {

    OptionsDialogContext context{
        &settings,
        &showTextEditor,
        &defaultOutputDirectory,
        &sapiRateAdjustment};

    return DialogBoxParamW(
        instance,
        MAKEINTRESOURCEW(IDD_OPTIONS),
        owner,
        optionsDialogProcedure,
        reinterpret_cast<LPARAM>(&context));
}

} // namespace spokenloom::app
