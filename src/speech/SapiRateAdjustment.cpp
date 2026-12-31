#include "SapiRateAdjustment.h"

namespace spokenloom::speech {

bool applySapiRateAdjustment(
    ISpVoice* voice,
    int requestedRate,
    std::string& error) {

    error.clear();
    if (voice == nullptr) {
        error = "The SAPI voice is unavailable.";
        return false;
    }

    const LONG expectedRate = static_cast<LONG>(
        clampSapiRateAdjustment(requestedRate));
    HRESULT result = voice->SetRate(expectedRate);
    if (FAILED(result)) {
        error = "ISpVoice::SetRate failed (HRESULT " +
            std::to_string(static_cast<unsigned long>(result)) + ").";
        return false;
    }

    LONG actualRate = 0;
    result = voice->GetRate(&actualRate);
    if (FAILED(result)) {
        error = "ISpVoice::GetRate failed after setting the speaking rate (HRESULT " +
            std::to_string(static_cast<unsigned long>(result)) + ").";
        return false;
    }

    if (actualRate != expectedRate) {
        error = "The SAPI voice did not retain the requested speaking-rate adjustment.";
        return false;
    }

    return true;
}

} // namespace spokenloom::speech
