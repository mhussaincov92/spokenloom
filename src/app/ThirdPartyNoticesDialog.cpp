#include "ThirdPartyNoticesDialog.h"

#include "resource.h"

#include <limits>
#include <string>

namespace spokenloom::app {
namespace {

std::wstring decodeUtf8(const char* bytes, std::size_t byteCount) {
    if (bytes == nullptr || byteCount == 0U ||
        byteCount > static_cast<std::size_t>((std::numeric_limits<int>::max)())) {
        return {};
    }

    const int inputLength = static_cast<int>(byteCount);
    const int required = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, bytes, inputLength, nullptr, 0);
    if (required <= 0) {
        return {};
    }

    std::wstring result(static_cast<std::size_t>(required), L'\0');
    if (MultiByteToWideChar(
            CP_UTF8,
            MB_ERR_INVALID_CHARS,
            bytes,
            inputLength,
            result.data(),
            required) != required) {
        return {};
    }
    return result;
}

INT_PTR CALLBACK noticesDialogProcedure(
    HWND dialog,
    UINT message,
    WPARAM wParam,
    LPARAM) {

    switch (message) {
    case WM_INITDIALOG: {
        HWND notices = GetDlgItem(dialog, IDC_THIRD_PARTY_NOTICES_TEXT);
        if (notices == nullptr) {
            return TRUE;
        }

        SendMessageW(notices, EM_SETLIMITTEXT, 8'000'000, 0);
        HMODULE application = GetModuleHandleW(nullptr);
        HRSRC resource = FindResourceW(
            application,
            MAKEINTRESOURCEW(IDR_SPOKENLOOM_PDFIUM_LICENSES),
            RT_RCDATA);

        if (resource == nullptr) {
            SetWindowTextW(
                notices,
                L"The third-party licence notices were not included in this build.");
        } else {
            const DWORD size = SizeofResource(application, resource);
            HGLOBAL loaded = LoadResource(application, resource);
            const char* bytes = loaded == nullptr
                ? nullptr
                : static_cast<const char*>(LockResource(loaded));
            const std::wstring content = decodeUtf8(bytes, size);
            if (content.empty()) {
                SetWindowTextW(
                    notices,
                    L"The embedded licence notices could not be decoded.");
            } else {
                SetWindowTextW(notices, content.c_str());
            }
        }

        SendMessageW(notices, EM_SETSEL, 0, 0);
        SetFocus(notices);
        return FALSE;
    }

    case WM_COMMAND:
        if (LOWORD(wParam) == IDOK || LOWORD(wParam) == IDCANCEL) {
            EndDialog(dialog, IDOK);
            return TRUE;
        }
        break;

    default:
        break;
    }
    return FALSE;
}

} // namespace

INT_PTR showThirdPartyNoticesDialog(
    HINSTANCE instance,
    HWND owner) {
    return DialogBoxParamW(
        instance,
        MAKEINTRESOURCEW(IDD_THIRD_PARTY_NOTICES),
        owner,
        noticesDialogProcedure,
        0);
}

} // namespace spokenloom::app
