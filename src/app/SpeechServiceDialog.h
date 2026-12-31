#pragma once

#include <windows.h>

#include "../speech/OpenAiCompatibleSpeechSettings.h"

namespace spokenloom::app {

INT_PTR showSpeechServiceDialog(
    HINSTANCE instance,
    HWND owner,
    speech::OpenAiCompatibleSpeechSettings& settings,
    std::wstring& error);

} // namespace spokenloom::app
