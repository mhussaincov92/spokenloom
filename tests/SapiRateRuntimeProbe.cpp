#include <windows.h>
#include <sapi.h>
#include <sphelper.h>
#include <wrl/client.h>

#include <array>
#include <iostream>
#include <string>

#include "speech/SapiRateAdjustment.h"

namespace {

using Microsoft::WRL::ComPtr;

bool check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << "\n";
        return false;
    }
    std::cout << "PASS: " << message << "\n";
    return true;
}

class ComApartment final {
public:
    ComApartment() : result_(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {}
    ~ComApartment() {
        if (SUCCEEDED(result_)) CoUninitialize();
    }
    [[nodiscard]] HRESULT result() const noexcept { return result_; }
private:
    HRESULT result_;
};

bool synthesizeAtRate(ISpVoice* voice, int rate) {
    std::string error;
    if (!spokenloom::speech::applySapiRateAdjustment(voice, rate, error)) {
        std::cerr << "FAIL: Could not apply speaking rate " << rate
                  << ": " << error << "\n";
        return false;
    }

    ComPtr<IStream> memoryStream;
    HRESULT result = CreateStreamOnHGlobal(
        nullptr, TRUE, memoryStream.GetAddressOf());
    if (FAILED(result)) {
        std::cerr << "FAIL: Could not create the in-memory SAPI stream.\n";
        return false;
    }

    ComPtr<ISpStream> speechStream;
    result = CoCreateInstance(
        CLSID_SpStream,
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(speechStream.GetAddressOf()));
    if (FAILED(result)) {
        std::cerr << "FAIL: Could not create the SAPI output stream.\n";
        return false;
    }

    WAVEFORMATEX format{};
    format.wFormatTag = WAVE_FORMAT_PCM;
    format.nChannels = 1;
    format.nSamplesPerSec = 22'050;
    format.wBitsPerSample = 16;
    format.nBlockAlign = 2;
    format.nAvgBytesPerSec = format.nSamplesPerSec * format.nBlockAlign;
    format.cbSize = 0;

    result = speechStream->SetBaseStream(
        memoryStream.Get(), SPDFID_WaveFormatEx, &format);
    if (FAILED(result)) {
        std::cerr << "FAIL: Could not set the SAPI PCM stream format.\n";
        return false;
    }

    result = voice->SetOutput(speechStream.Get(), FALSE);
    if (FAILED(result)) {
        std::cerr << "FAIL: Could not connect the SAPI voice to memory.\n";
        return false;
    }

    result = voice->Speak(
        L"Spokenloom speaking-rate integration test.", SPF_DEFAULT, nullptr);
    const HRESULT detachResult = voice->SetOutput(nullptr, FALSE);
    speechStream.Reset();

    if (FAILED(result)) {
        std::cerr << "FAIL: SAPI synthesis failed at rate " << rate
                  << " (HRESULT " << static_cast<unsigned long>(result)
                  << ").\n";
        return false;
    }
    if (FAILED(detachResult)) {
        std::cerr << "FAIL: Could not detach the SAPI output stream.\n";
        return false;
    }

    STATSTG status{};
    result = memoryStream->Stat(&status, STATFLAG_NONAME);
    if (FAILED(result) || status.cbSize.QuadPart == 0 ||
        (status.cbSize.QuadPart % 2) != 0) {
        std::cerr << "FAIL: SAPI produced no complete 16-bit audio samples at rate "
                  << rate << ".\n";
        return false;
    }

    std::cout << "PASS: SAPI read back rate " << rate
              << " and generated audio with that rate selected.\n";
    return true;
}

} // namespace

int main() {
    using namespace spokenloom::speech;
    bool passed = true;

    passed = check(
        clampSapiRateAdjustment(-100) == -10,
        "Values below the SAPI range clamp to -10.") && passed;
    passed = check(
        clampSapiRateAdjustment(100) == 10,
        "Values above the SAPI range clamp to +10.") && passed;
    passed = check(
        clampSapiRateAdjustment(0) == 0,
        "Zero remains the normal speaking rate.") && passed;
    passed = check(
        clampSapiRateAdjustment(-10) == -10 &&
            clampSapiRateAdjustment(10) == 10,
        "The slowest and fastest documented settings are preserved.") && passed;

    for (int rate = -10; rate <= 10; ++rate) {
        passed = check(
            clampSapiRateAdjustment(rate) == rate,
            "Every supported slider position is accepted.") && passed;
    }
    if (!passed) return 1;

    ComApartment apartment;
    if (FAILED(apartment.result()) && apartment.result() != RPC_E_CHANGED_MODE) {
        std::cerr << "FAIL: Could not initialise COM for the SAPI integration test.\n";
        return 1;
    }

    ComPtr<ISpVoice> voice;
    HRESULT result = CoCreateInstance(
        CLSID_SpVoice,
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(voice.GetAddressOf()));
    if (FAILED(result)) {
        std::cerr << "FAIL: Could not create a SAPI voice (HRESULT "
                  << static_cast<unsigned long>(result) << ").\n";
        return 1;
    }

    ComPtr<IEnumSpObjectTokens> tokens;
    result = SpEnumTokens(
        SPCAT_VOICES, nullptr, nullptr, tokens.GetAddressOf());
    ULONG voiceCount = 0;
    if (SUCCEEDED(result)) result = tokens->GetCount(&voiceCount);
    if (FAILED(result) || voiceCount == 0) {
        std::string error;
        if (!applySapiRateAdjustment(voice.Get(), 6, error)) {
            std::cerr << "FAIL: SAPI did not accept and retain a selected rate: "
                      << error << "\n";
            return 1;
        }
        std::cout << "SKIP: No installed SAPI 5 voice is available for speech "
                     "generation; SetRate/GetRate was verified.\n";
        return 0;
    }

    ComPtr<ISpObjectToken> token;
    result = tokens->Item(0, token.GetAddressOf());
    if (FAILED(result) || FAILED(voice->SetVoice(token.Get()))) {
        std::cerr << "FAIL: Could not select an installed SAPI 5 voice.\n";
        return 1;
    }

    constexpr std::array<int, 3> synthesisRates{-10, 0, 10};
    for (const int rate : synthesisRates) {
        if (!synthesizeAtRate(voice.Get(), rate)) passed = false;
    }

    if (!passed) return 1;
    std::cout << "PASS: SAPI speaking-rate integration tests succeeded.\n";
    return 0;
}
