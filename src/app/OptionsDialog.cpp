#include "OptionsDialog.h"

#include "resource.h"

namespace spokenloom::app {
namespace {

struct OptionsDialogContext {
    audio::EncoderSettings* settings;
    bool* showTextEditor;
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
            context->showTextEditor == nullptr) {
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

        CheckDlgButton(
            dialog,
            IDC_SHOW_TEXT_EDITOR,
            *context->showTextEditor ? BST_CHECKED : BST_UNCHECKED);

        return TRUE;
    }

    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDOK: {
            if (context == nullptr || context->settings == nullptr ||
                context->showTextEditor == nullptr) {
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
    bool& showTextEditor) {

    OptionsDialogContext context{&settings, &showTextEditor};

    return DialogBoxParamW(
        instance,
        MAKEINTRESOURCEW(IDD_OPTIONS),
        owner,
        optionsDialogProcedure,
        reinterpret_cast<LPARAM>(&context));
}

} // namespace spokenloom::app
