#pragma once

#include <cstdint>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>

#include "../audio/AudioFormat.h"

namespace spokenloom::speech {

class IAudioStreamSink {
public:
    virtual ~IAudioStreamSink() = default;

    // Called before the first audio chunk. Providers report their native
    // PCM format; the pipeline converts it to the requested output format.
    virtual bool onAudioFormat(const audio::AudioFormat& format) = 0;

    // PCM samples are interleaved according to the most recent format.
    // Returning false asks the provider to stop producing audio.
    virtual bool onPcm16(std::span<const std::int16_t> samples) = 0;
};

struct SpeechProviderInfo {
    std::string id;
    std::string displayName;
    bool requiresNetwork{false};
};

struct SpeechRequest {
    audio::AudioFormat outputFormat;
};

class ISpeechProvider {
public:
    virtual ~ISpeechProvider() = default;

    [[nodiscard]] virtual const SpeechProviderInfo& info() const noexcept = 0;

    // Implementations may block while producing audio, but must observe
    // stopToken and stop promptly when cancellation is requested.
    virtual bool generate(
        std::wstring_view text,
        const SpeechRequest& request,
        IAudioStreamSink& sink,
        std::stop_token stopToken,
        std::string& error) = 0;
};

} // namespace spokenloom::speech
