#pragma once

#include <windows.h>

#include "../audio/EncoderSettings.h"

namespace spokenloom::app {

INT_PTR showOptionsDialog(
    HINSTANCE instance,
    HWND owner,
    audio::EncoderSettings& settings);

} // namespace spokenloom::app
