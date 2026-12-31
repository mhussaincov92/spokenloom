#pragma once

#include <chrono>

namespace spokenloom::audio {

// Timings from one SAPI-to-encoder operation. The speech/PCM figure excludes
// time spent inside encoder write calls. Encoder finalisation is measured
// separately after SAPI has finished generating the final chunk.
struct ConversionMetrics {
    std::chrono::nanoseconds speechAndPcmPreparation{0};
    std::chrono::nanoseconds encoderWrite{0};
    std::chrono::nanoseconds encoderFinalisation{0};
};

} // namespace spokenloom::audio
