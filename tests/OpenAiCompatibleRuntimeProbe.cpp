#include <iostream>
#include <string>

#include "speech/OpenAiCompatibleRequest.h"

namespace {

bool check(bool passed, const char* message) {
    if (!passed) {
        std::cerr << "FAIL: " << message << "\n";
        return false;
    }
    std::cout << "PASS: " << message << "\n";
    return true;
}

} // namespace

int main() {
    using namespace spokenloom::speech;

    bool passed = true;
    OpenAiCompatibleSpeechSettings settings;
    settings.baseUrl = L"https://api.openai.com/v1";
    settings.model = L"model-that-does-not-need-to-be-in-a-built-in-list";
    settings.voice = L"voice_british_01";
    settings.instructions = L"Read clearly, with a gentle British accent.";
    settings.sendSpeed = true;
    settings.speed = 0.85;

    OpenAiCompatibleEndpoint endpoint;
    std::wstring error;
    passed = check(
        resolveOpenAiCompatibleEndpoint(settings.baseUrl, endpoint, error) &&
            endpoint.host == L"api.openai.com" &&
            endpoint.path == L"/v1/audio/speech" &&
            endpoint.requestFlags != 0,
        "HTTPS base URLs resolve to the standard /audio/speech route.") && passed;

    std::string body;
    const std::wstring input =
        L"Quote: \\"hello\\". Path: C:\\\\Books\\\\one. New line:\\nCaf\\u00E9.";
    passed = check(
        buildOpenAiCompatibleSpeechRequest(settings, input, body, error),
        "A request with model, voice, speed and instructions can be built.") && passed;
    passed = check(
        body.find("\\"model\\":\\"model-that-does-not-need-to-be-in-a-built-in-list\\"") != std::string::npos &&
            body.find("\\"voice\\":\\"voice_british_01\\"") != std::string::npos &&
            body.find("\\"response_format\\":\\"wav\\"") != std::string::npos &&
            body.find("\\"speed\\":0.85") != std::string::npos,
        "The request uses configurable model/voice and includes WAV plus optional speed.") && passed;
    passed = check(
        body.find("\\\\\\"hello\\\\\\"") != std::string::npos &&
            body.find("Caf\\xC3\\xA9") != std::string::npos &&
            body.find("\\\\n") != std::string::npos,
        "Quotes, backslashes, newlines and UTF-8 text are escaped safely.") && passed;

    settings.baseUrl = L"http://127.0.0.1:8880/v1";
    passed = check(
        resolveOpenAiCompatibleEndpoint(settings.baseUrl, endpoint, error) &&
            endpoint.host == L"127.0.0.1" &&
            endpoint.path == L"/v1/audio/speech" &&
            endpoint.requestFlags == 0,
        "Plain HTTP is accepted for a loopback-only local service.") && passed;

    settings.baseUrl = L"http://speech.example.com/v1";
    passed = check(
        !resolveOpenAiCompatibleEndpoint(settings.baseUrl, endpoint, error) &&
            !error.empty(),
        "Plain HTTP to a remote host is refused.") && passed;

    settings.baseUrl = L"https://api.example.com/v1?token=leak";
    passed = check(
        !resolveOpenAiCompatibleEndpoint(settings.baseUrl, endpoint, error),
        "Query strings and embedded URL credentials are refused.") && passed;

    settings.baseUrl = L"https://api.example.com/v1";
    settings.sendSpeed = false;
    passed = check(
        buildOpenAiCompatibleSpeechRequest(settings, L"Hello.", body, error) &&
            body.find("\\"speed\\"") == std::string::npos,
        "Speed is omitted unless the user enables the optional parameter.") && passed;

    settings.sendSpeed = true;
    settings.speed = 9.0;
    passed = check(
        !buildOpenAiCompatibleSpeechRequest(settings, L"Hello.", body, error),
        "Unsupported speed values are rejected before a network request.") && passed;

    settings.sendSpeed = false;
    settings.speed = 1.0;
    passed = check(
        !buildOpenAiCompatibleSpeechRequest(
            settings,
            std::wstring(4097U, L'x'),
            body,
            error),
        "Requests beyond the 4096-character compatibility limit are rejected.") && passed;

    if (!passed) return 1;
    std::cout << "PASS: OpenAI-compatible request tests succeeded.\n";
    return 0;
}
