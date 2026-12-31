#pragma once

#include <string>

namespace spokenloom::speech {

struct OpenAiCompatibleSpeechSettings {
    bool enabled{false};
    std::wstring baseUrl;
    std::wstring model;
    std::wstring voice;
    std::wstring instructions;
    bool sendSpeed{false};
    double speed{1.0};
};

} // namespace spokenloom::speech
