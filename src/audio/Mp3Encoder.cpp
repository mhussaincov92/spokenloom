#include "Mp3Encoder.h"

#include <windows.h>
#include <mfapi.h>
#include <mfobjects.h>
#include <mferror.h>
#include <ks.h>
#include <ksmedia.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <limits>
#include <vector>

namespace spokenloom::audio {
namespace {

std::string hresultText(const char* operation, HRESULT result) {
    char buffer[192]{};
    std::snprintf(
        buffer,
        sizeof(buffer),
        "%s failed (HRESULT 0x%08lX).",
        operation,
        static_cast<unsigned long>(result));
    return buffer;
}

bool isMpeg1Rate(std::uint32_t sampleRateHz) {
    return sampleRateHz == 32'000 ||
        sampleRateHz == 44'100 ||
        sampleRateHz == 48'000;
}

bool isMpeg2Rate(std::uint32_t sampleRateHz) {
    return sampleRateHz == 8'000 ||
        sampleRateHz == 11'025 ||
        sampleRateHz == 12'000 ||
        sampleRateHz == 16'000 ||
        sampleRateHz == 22'050 ||
        sampleRateHz == 24'000;
}

bool hasValue(
    const std::vector<std::uint32_t>& values,
    std::uint32_t value) {

    return std::find(values.begin(), values.end(), value) != values.end();
}

bool isSupportedCombination(
    std::uint32_t sampleRateHz,
    ChannelLayout channels,
    std::uint32_t bitrateBps) {

    static const std::vector<std::uint32_t> mpeg1Bitrates{
        32'000, 40'000, 48'000, 56'000, 64'000, 80'000, 96'000,
        112'000, 128'000, 144'000, 160'000, 192'000, 224'000,
        256'000, 320'000
    };

    static const std::vector<std::uint32_t> mpeg2Bitrates{
        8'000, 16'000, 24'000, 32'000, 40'000, 48'000, 56'000,
        64'000, 80'000, 96'000, 112'000, 144'000, 160'000
    };

    if (isMpeg1Rate(sampleRateHz)) {
        return hasValue(mpeg1Bitrates, bitrateBps);
    }

    if (!isMpeg2Rate(sampleRateHz)) {
        return false;
    }

    // The Windows MP3 encoder excludes the 80-160 kbps combinations at
    // 8 kHz, 11.025 kHz, and 12 kHz.
    const bool lowMpeg2Rate =
        sampleRateHz == 8'000 ||
        sampleRateHz == 11'025 ||
        sampleRateHz == 12'000;

    if (lowMpeg2Rate && bitrateBps >= 80'000) {
        return false;
    }

    // The Windows encoder documents no 8/16/24 kbps stereo output at 8 kHz.
    if (sampleRateHz == 8'000 &&
        channels == ChannelLayout::Stereo &&
        (bitrateBps == 8'000 || bitrateBps == 16'000 || bitrateBps == 24'000)) {
        return false;
    }

    if (hasValue(mpeg2Bitrates, bitrateBps)) {
        return true;
    }

    // Additional Windows encoder combinations beyond the standard tables.
    if (bitrateBps == 18'000 || bitrateBps == 20'000) {
        if (sampleRateHz == 11'025 || sampleRateHz == 12'000) {
            return true;
        }
        if (sampleRateHz == 8'000) {
            return channels == ChannelLayout::Stereo;
        }
        if (sampleRateHz == 16'000) {
            return channels == ChannelLayout::Mono;
        }
    }

    return false;
}

HRESULT setAudioType(IMFMediaType* mediaType, REFGUID subtype,
                     const AudioFormat& format, bool output,
                     std::uint32_t bitrateBps) {

    HRESULT result = mediaType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    if (SUCCEEDED(result)) {
        result = mediaType->SetGUID(MF_MT_SUBTYPE, subtype);
    }
    if (SUCCEEDED(result)) {
        result = mediaType->SetUINT32(
            MF_MT_AUDIO_NUM_CHANNELS,
            format.channelCount());
    }
    if (SUCCEEDED(result)) {
        result = mediaType->SetUINT32(
            MF_MT_AUDIO_SAMPLES_PER_SECOND,
            format.sampleRateHz);
    }

    const UINT32 channelMask = format.channels == ChannelLayout::Mono
        ? SPEAKER_FRONT_CENTER
        : (SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT);

    if (SUCCEEDED(result)) {
        result = mediaType->SetUINT32(MF_MT_AUDIO_CHANNEL_MASK, channelMask);
    }

    if (output) {
        if (SUCCEEDED(result)) {
            result = mediaType->SetUINT32(
                MF_MT_AUDIO_AVG_BYTES_PER_SECOND,
                bitrateBps / 8);
        }
    } else {
        const UINT32 blockAlign =
            static_cast<UINT32>(format.channelCount()) * sizeof(std::int16_t);

        if (SUCCEEDED(result)) {
            result = mediaType->SetUINT32(
                MF_MT_AUDIO_BITS_PER_SAMPLE,
                16);
        }
        if (SUCCEEDED(result)) {
            result = mediaType->SetUINT32(
                MF_MT_AUDIO_BLOCK_ALIGNMENT,
                blockAlign);
        }
        if (SUCCEEDED(result)) {
            result = mediaType->SetUINT32(
                MF_MT_AUDIO_AVG_BYTES_PER_SECOND,
                format.sampleRateHz * blockAlign);
        }
    }

    return result;
}

} // namespace

Mp3Encoder::Mp3Encoder() {
    capabilities_.supportsMono = true;
    capabilities_.supportsStereo = true;
    capabilities_.sampleRates.rule = SampleRateRule::ExplicitRates;
    capabilities_.sampleRates.supportedRatesHz = {
        8'000, 11'025, 12'000, 16'000, 22'050, 24'000,
        32'000, 44'100, 48'000
    };
    capabilities_.minimumBitrateBps = 8'000;
    capabilities_.maximumBitrateBps = 320'000;
    capabilities_.supportsCustomBitrate = false;
    capabilities_.supportedBitratesBps = {
        8'000, 16'000, 24'000, 32'000, 40'000, 48'000, 56'000,
        18'000, 20'000, 64'000, 80'000, 96'000, 112'000,
        128'000, 144'000, 160'000, 192'000, 224'000, 256'000, 320'000
    };
}

Mp3Encoder::~Mp3Encoder() {
    abort();
}

const EncoderCapabilities& Mp3Encoder::capabilities() const noexcept {
    return capabilities_;
}

bool Mp3Encoder::begin(
    const std::filesystem::path& destination,
    const EncoderSettings& settings,
    std::string& error) {

    abort();
    error.clear();

    const AudioFormat format = settings.outputFormat();
    if (!format.isValid() ||
        format.sampleFormat != SampleFormat::Signed16BitInteger) {
        error = "MP3 output requires a valid 16-bit PCM format.";
        return false;
    }

    if (!capabilities_.sampleRates.supports(format.sampleRateHz)) {
        error = "The Windows MP3 encoder does not support this sample rate. "
                "Supported rates include 8000, 11025, 12000, 16000, 22050, "
                "24000, 32000, 44100, and 48000 Hz.";
        return false;
    }

    const std::uint32_t bitrate = settings.targetBitrateBps;
    if (!isSupportedCombination(format.sampleRateHz, format.channels, bitrate)) {
        error = "The selected bitrate is not supported by the Windows MP3 "
                "encoder for this sample rate and channel layout. Choose a "
                "valid MPEG Layer III bitrate for the selected format.";
        return false;
    }

    settings_ = settings;
    destination_ = destination;
    framesWritten_ = 0;

    HRESULT result = MFStartup(MF_VERSION, MFSTARTUP_FULL);
    if (FAILED(result)) {
        error = hresultText("Starting Windows Media Foundation", result);
        return false;
    }
    mediaFoundationStarted_ = true;

    result = MFCreateSinkWriterFromURL(
        destination_.c_str(),
        nullptr,
        nullptr,
        sinkWriter_.GetAddressOf());

    if (FAILED(result)) {
        error = hresultText("Opening the MP3 output file", result);
        abort();
        return false;
    }
    outputMayExist_ = true;

    Microsoft::WRL::ComPtr<IMFMediaType> outputType;
    result = MFCreateMediaType(outputType.GetAddressOf());
    if (SUCCEEDED(result)) {
        result = setAudioType(
            outputType.Get(),
            MFAudioFormat_MP3,
            format,
            true,
            bitrate);
    }
    if (FAILED(result)) {
        error = hresultText("Configuring the MP3 output format", result);
        abort();
        return false;
    }

    result = sinkWriter_->AddStream(outputType.Get(), &streamIndex_);
    if (FAILED(result)) {
        error = hresultText("Adding the MP3 output stream", result);
        abort();
        return false;
    }

    Microsoft::WRL::ComPtr<IMFMediaType> inputType;
    result = MFCreateMediaType(inputType.GetAddressOf());
    if (SUCCEEDED(result)) {
        result = setAudioType(
            inputType.Get(),
            MFAudioFormat_PCM,
            format,
            false,
            bitrate);
    }
    if (FAILED(result)) {
        error = hresultText("Configuring the PCM input format", result);
        abort();
        return false;
    }

    result = sinkWriter_->SetInputMediaType(
        streamIndex_,
        inputType.Get(),
        nullptr);

    if (FAILED(result)) {
        error = hresultText("Connecting PCM to the MP3 encoder", result);
        abort();
        return false;
    }

    result = sinkWriter_->BeginWriting();
    if (FAILED(result)) {
        error = hresultText("Starting MP3 encoding", result);
        abort();
        return false;
    }

    active_ = true;
    return true;
}

bool Mp3Encoder::writePcm16(
    std::span<const std::int16_t> interleavedSamples,
    std::string& error) {

    error.clear();

    if (!active_ || sinkWriter_ == nullptr) {
        error = "The MP3 encoder has not been started.";
        return false;
    }

    const std::size_t channels = settings_.outputChannels == ChannelLayout::Mono
        ? 1
        : 2;

    if ((interleavedSamples.size() % channels) != 0) {
        error = "The PCM block does not contain complete audio frames.";
        return false;
    }

    if (interleavedSamples.empty()) {
        return true;
    }

    const std::size_t byteCount =
        interleavedSamples.size() * sizeof(std::int16_t);

    if (byteCount > (std::numeric_limits<DWORD>::max)()) {
        error = "The PCM block is too large for a Media Foundation sample.";
        return false;
    }

    Microsoft::WRL::ComPtr<IMFMediaBuffer> buffer;
    HRESULT result = MFCreateMemoryBuffer(
        static_cast<DWORD>(byteCount),
        buffer.GetAddressOf());

    if (FAILED(result)) {
        error = hresultText("Allocating an MP3 input buffer", result);
        return false;
    }

    BYTE* destination = nullptr;
    DWORD maximumLength = 0;
    DWORD currentLength = 0;
    result = buffer->Lock(&destination, &maximumLength, &currentLength);
    if (FAILED(result)) {
        error = hresultText("Locking an MP3 input buffer", result);
        return false;
    }

    std::memcpy(destination, interleavedSamples.data(), byteCount);
    result = buffer->Unlock();
    if (FAILED(result)) {
        error = hresultText("Unlocking an MP3 input buffer", result);
        return false;
    }

    result = buffer->SetCurrentLength(static_cast<DWORD>(byteCount));
    if (FAILED(result)) {
        error = hresultText("Setting the MP3 input buffer length", result);
        return false;
    }

    Microsoft::WRL::ComPtr<IMFSample> sample;
    result = MFCreateSample(sample.GetAddressOf());
    if (SUCCEEDED(result)) {
        result = sample->AddBuffer(buffer.Get());
    }
    if (FAILED(result)) {
        error = hresultText("Creating an MP3 encoder sample", result);
        return false;
    }

    const std::uint64_t frameCount = interleavedSamples.size() / channels;
    const std::uint64_t sampleRate = settings_.outputSampleRateHz;
    const LONGLONG startTime = static_cast<LONGLONG>(
        framesWritten_ * 10'000'000ULL / sampleRate);
    const LONGLONG endTime = static_cast<LONGLONG>(
        (framesWritten_ + frameCount) * 10'000'000ULL / sampleRate);
    const LONGLONG duration = endTime - startTime;

    result = sample->SetSampleTime(startTime);
    if (SUCCEEDED(result)) {
        result = sample->SetSampleDuration(duration);
    }
    if (FAILED(result)) {
        error = hresultText("Setting MP3 sample timing", result);
        return false;
    }

    result = sinkWriter_->WriteSample(streamIndex_, sample.Get());
    if (FAILED(result)) {
        error = hresultText("Writing audio to the MP3 encoder", result);
        return false;
    }

    framesWritten_ += frameCount;
    return true;
}

bool Mp3Encoder::finish(std::string& error) {
    error.clear();

    if (!active_ || sinkWriter_ == nullptr) {
        error = "The MP3 encoder is not active.";
        return false;
    }

    const HRESULT result = sinkWriter_->Finalize();
    sinkWriter_.Reset();
    active_ = false;

    if (mediaFoundationStarted_) {
        MFShutdown();
        mediaFoundationStarted_ = false;
    }

    if (FAILED(result)) {
        error = hresultText("Finalising the MP3 file", result);
        if (outputMayExist_) {
            DeleteFileW(destination_.c_str());
            outputMayExist_ = false;
        }
        return false;
    }

    outputMayExist_ = false;
    destination_.clear();
    return true;
}

void Mp3Encoder::abort() noexcept {
    sinkWriter_.Reset();
    active_ = false;

    if (mediaFoundationStarted_) {
        MFShutdown();
        mediaFoundationStarted_ = false;
    }

    if (outputMayExist_ && !destination_.empty()) {
        DeleteFileW(destination_.c_str());
    }

    outputMayExist_ = false;
    destination_.clear();
    framesWritten_ = 0;
}

} // namespace spokenloom::audio
