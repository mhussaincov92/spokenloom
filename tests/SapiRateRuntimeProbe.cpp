#include <iostream>

#include "speech/SapiRateAdjustment.h"

namespace {

bool check(bool condition, const char* message) {
    if (!condition) {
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
    std::cout << "PASS: SAPI speaking-rate tests succeeded.\n";
    return 0;
}
