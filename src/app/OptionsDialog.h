#pragma once

#include <windows.h>

#include <string>

#include "../audio/EncoderSettings.h"

namespace spokenloom::app {

INT_PTR showOptionsDialog(
    HINSTANCE instance,
    HWND owner,
    audio::EncoderSettings& settings,
    bool& showTextEditor,
    std::wstring& defaultOutputDirectory,
    int& sapiRateAdjustment);

} // namespace spokenloom::app
