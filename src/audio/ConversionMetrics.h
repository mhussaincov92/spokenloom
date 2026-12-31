#pragma once

#include <chrono>

namespace spokenloom::audio {

// Timings and playable-audio measurements for one speech-to-encoder operation.
// Speech/provider time includes network wait and PCM preparation, but excludes
// time spent inside encoder write calls. External service CPU time is not local.
struct ConversionMetrics {
    std::chrono::nanoseconds speechAndPcmPreparation{0};
    std::chrono::nanoseconds encoderWrite{0};
    std::chrono::nanoseconds encoderFinalisation{0};
    std::chrono::nanoseconds generatedAudioDuration{0};
};

} // namespace spokenloom::audio
