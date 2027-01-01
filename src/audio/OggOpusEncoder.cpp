#include "OggOpusEncoder.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <limits>
#include <random>
#include <system_error>

#include <opus.h>
#include <opus_defines.h>

namespace spokenloom::audio {
namespace {

constexpr std::uint32_t kOpusSampleRate = 48'000;
constexpr std::uint32_t kMinimumBitrateBps = 500;
constexpr std::uint32_t kMaximumBitrateBps = 512'000;
constexpr std::size_t kMaximumOpusPacketBytes = 4'000;

bool isOpusInputRate(std::uint32_t rate) {
    return rate == 8'000 || rate == 12'000 || rate == 16'000 ||
        rate == 24'000 || rate == 48'000;
}

void appendLe16(std::vector<unsigned char>& bytes, std::uint16_t value) {
    bytes.push_back(static_cast<unsigned char>(value & 0xffU));
    bytes.push_back(static_cast<unsigned char>((value >> 8U) & 0xffU));
}

void appendLe32(std::vector<unsigned char>& bytes, std::uint32_t value) {
    for (unsigned int shift = 0; shift < 32; shift += 8) {
        bytes.push_back(static_cast<unsigned char>((value >> shift) & 0xffU));
    }
}

void setLe32(std::vector<unsigned char>& bytes, std::size_t offset,
             std::uint32_t value) {
    for (unsigned int shift = 0; shift < 32; shift += 8) {
        bytes[offset + shift / 8] =
            static_cast<unsigned char>((value >> shift) & 0xffU);
    }
}

void appendLe64(std::vector<unsigned char>& bytes, std::uint64_t value) {
    for (unsigned int shift = 0; shift < 64; shift += 8) {
        bytes.push_back(static_cast<unsigned char>((value >> shift) & 0xffU));
    }
}

std::uint32_t oggCrc(const std::vector<unsigned char>& page) {
    std::uint32_t crc = 0;
    for (const unsigned char value : page) {
        crc ^= static_cast<std::uint32_t>(value) << 24U;
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc & 0x80000000U) != 0
                ? (crc << 1U) ^ 0x04c11db7U
                : crc << 1U;
        }
    }
    return crc;
}

std::uint32_t makeStreamSerial() {
    try {
        std::random_device source;
        const std::uint32_t high = static_cast<std::uint32_t>(source());
        const std::uint32_t low = static_cast<std::uint32_t>(source());
        const std::uint32_t serial = (high << 16U) ^ low;
        return serial == 0 ? 1U : serial;
    } catch (...) {
        const auto ticks = static_cast<std::uint64_t>(
            std::chrono::steady_clock::now().time_since_epoch().count());
        const auto serial = static_cast<std::uint32_t>(ticks ^ (ticks >> 32U));
        return serial == 0 ? 1U : serial;
    }
}

} // namespace

OggOpusEncoder::OggOpusEncoder() {
    capabilities_.supportsMono = true;
    capabilities_.supportsStereo = true;
    capabilities_.sampleRates.rule = SampleRateRule::ExplicitRates;
    capabilities_.sampleRates.supportedRatesHz = {
        8'000, 12'000, 16'000, 24'000, 48'000
    };
    capabilities_.minimumBitrateBps = kMinimumBitrateBps;
    capabilities_.maximumBitrateBps = kMaximumBitrateBps;
    capabilities_.supportsCustomBitrate = true;
}

OggOpusEncoder::~OggOpusEncoder() {
    abort();
}

const EncoderCapabilities& OggOpusEncoder::capabilities() const noexcept {
    return capabilities_;
}

bool OggOpusEncoder::begin(
    const std::filesystem::path& destination,
    const EncoderSettings& settings,
    std::string& error) {

    abort();
    error.clear();

    const AudioFormat format = settings.outputFormat();
    if (!format.isValid() ||
        format.sampleFormat != SampleFormat::Signed16BitInteger) {
        error = "Ogg Opus requires valid signed 16-bit PCM input.";
        return false;
    }

    if (!isOpusInputRate(format.sampleRateHz)) {
        error =
            "Opus accepts input rates of 8000, 12000, 16000, 24000, or "
            "48000 Hz. Choose one of these values; Spokenloom will not "
            "silently resample or substitute another rate.";
        return false;
    }

    if (settings.targetBitrateBps < kMinimumBitrateBps ||
        settings.targetBitrateBps > kMaximumBitrateBps) {
        error = "Opus bitrate must be between 500 and 512000 bits per second.";
        return false;
    }

    settings_ = settings;
    destination_ = destination;
    channelCount_ = format.channelCount();
    frameSamplesPerChannel_ = format.sampleRateHz / 50U;
    streamSerial_ = makeStreamSerial();
    pageSequence_ = 0;
    totalInputFrames_ = 0;
    encodedInputFrames_ = 0;
    preSkipSamples48k_ = 0;
    pendingSamples_.clear();

    output_.open(destination_, std::ios::binary | std::ios::trunc);
    if (!output_) {
        error = "Could not create the Ogg Opus output file.";
        return false;
    }
    outputMayExist_ = true;

    int opusError = OPUS_OK;
    encoder_ = opus_encoder_create(
        static_cast<opus_int32>(format.sampleRateHz),
        static_cast<int>(channelCount_),
        OPUS_APPLICATION_AUDIO,
        &opusError);
    if (encoder_ == nullptr || opusError != OPUS_OK) {
        error = "libopus could not create the encoder (error " +
            std::to_string(opusError) + ").";
        abort();
        return false;
    }

    opusError = opus_encoder_ctl(
        encoder_,
        OPUS_SET_BITRATE(static_cast<opus_int32>(settings.targetBitrateBps)));
    if (opusError != OPUS_OK) {
        error = "libopus rejected the requested bitrate (error " +
            std::to_string(opusError) + ").";
        abort();
        return false;
    }

    opus_int32 lookahead = 0;
    opusError = opus_encoder_ctl(encoder_, OPUS_GET_LOOKAHEAD(&lookahead));
    if (opusError != OPUS_OK || lookahead < 0) {
        error = "libopus could not report its encoder lookahead.";
        abort();
        return false;
    }

    const std::uint32_t rateScale =
        kOpusSampleRate / format.sampleRateHz;
    preSkipSamples48k_ =
        static_cast<std::uint32_t>(lookahead) * rateScale;
    if (preSkipSamples48k_ > (std::numeric_limits<std::uint16_t>::max)()) {
        error = "The Opus encoder lookahead does not fit the Ogg Opus header.";
        abort();
        return false;
    }

    if (!writeHeaders(error)) {
        abort();
        return false;
    }

    active_ = true;
    return true;
}

bool OggOpusEncoder::writeHeaders(std::string& error) {
    std::vector<unsigned char> opusHead;
    opusHead.reserve(19);
    const char signature[] = "OpusHead";
    opusHead.insert(opusHead.end(), signature, signature + 8);
    opusHead.push_back(1); // OpusHead version 1.
    opusHead.push_back(channelCount_);
    appendLe16(opusHead, static_cast<std::uint16_t>(preSkipSamples48k_));
    appendLe32(opusHead, settings_.outputSampleRateHz);
    appendLe16(opusHead, 0); // Output gain.
    opusHead.push_back(0);   // Mapping family 0: mono or stereo.

    if (!writeOggPage(opusHead, true, false, 0, error)) {
        return false;
    }

    const std::string vendor = "Spokenloom";
    std::vector<unsigned char> opusTags;
    const char tagsSignature[] = "OpusTags";
    opusTags.insert(opusTags.end(), tagsSignature, tagsSignature + 8);
    appendLe32(opusTags, static_cast<std::uint32_t>(vendor.size()));
    opusTags.insert(opusTags.end(), vendor.begin(), vendor.end());
    appendLe32(opusTags, 0); // No user comments yet.

    return writeOggPage(opusTags, false, false, 0, error);
}

bool OggOpusEncoder::writeOggPage(
    const std::vector<unsigned char>& packet,
    bool beginningOfStream,
    bool endOfStream,
    std::uint64_t granulePosition,
    std::string& error) {

    if (!output_.is_open()) {
        error = "The Ogg Opus output stream is not open.";
        return false;
    }

    const std::size_t segmentCount = packet.size() / 255U + 1U;
    if (segmentCount > 255U) {
        error = "The encoded Opus packet is too large for one Ogg page.";
        return false;
    }

    std::vector<unsigned char> page;
    page.reserve(27U + segmentCount + packet.size());
    page.insert(page.end(), {'O', 'g', 'g', 'S'});
    page.push_back(0); // Ogg bitstream structure version.
    page.push_back(static_cast<unsigned char>(
        (beginningOfStream ? 0x02U : 0U) |
        (endOfStream ? 0x04U : 0U)));
    appendLe64(page, granulePosition);
    appendLe32(page, streamSerial_);
    appendLe32(page, pageSequence_++);
    appendLe32(page, 0); // Checksum is filled after the page is assembled.
    page.push_back(static_cast<unsigned char>(segmentCount));

    std::size_t remaining = packet.size();
    for (std::size_t index = 0; index < segmentCount; ++index) {
        const auto lace = static_cast<unsigned char>(
            (std::min)(remaining, std::size_t{255}));
        page.push_back(lace);
        remaining -= lace;
    }

    page.insert(page.end(), packet.begin(), packet.end());
    setLe32(page, 22, oggCrc(page));

    output_.write(
        reinterpret_cast<const char*>(page.data()),
        static_cast<std::streamsize>(page.size()));
    if (!output_) {
        error = "Writing an Ogg Opus page to the output file failed.";
        return false;
    }

    return true;
}

bool OggOpusEncoder::encodeFrame(
    const std::int16_t* samples,
    bool endOfStream,
    std::string& error) {

    if (encoder_ == nullptr || samples == nullptr) {
        error = "The Opus encoder is not ready.";
        return false;
    }

    std::vector<unsigned char> packet(kMaximumOpusPacketBytes);
    const int packetBytes = opus_encode(
        encoder_,
        reinterpret_cast<const opus_int16*>(samples),
        static_cast<int>(frameSamplesPerChannel_),
        packet.data(),
        static_cast<opus_int32>(packet.size()));

    if (packetBytes < 0) {
        error = "libopus failed to encode an audio frame (error " +
            std::to_string(packetBytes) + ").";
        return false;
    }
    packet.resize(static_cast<std::size_t>(packetBytes));

    encodedInputFrames_ += frameSamplesPerChannel_;
    // Intermediate pages count decoded PCM samples from time zero.
    // The OpusHead pre-skip is applied to playback, not added to every page.
    // The EOS granule alone includes the pre-skip offset and trims the final
    // padded packet back to the exact number of source samples.
    const std::uint64_t granulePosition = endOfStream
        ? static_cast<std::uint64_t>(preSkipSamples48k_) +
            (totalInputFrames_ * kOpusSampleRate) /
                settings_.outputSampleRateHz
        : (encodedInputFrames_ * kOpusSampleRate) /
            settings_.outputSampleRateHz;

    return writeOggPage(packet, false, endOfStream, granulePosition, error);
}

bool OggOpusEncoder::writePcm16(
    std::span<const std::int16_t> interleavedSamples,
    std::string& error) {

    error.clear();
    if (!active_ || encoder_ == nullptr || !output_.is_open()) {
        error = "The Ogg Opus encoder has not been started.";
        return false;
    }

    if ((interleavedSamples.size() % channelCount_) != 0) {
        error = "The PCM block does not contain complete audio frames.";
        return false;
    }
    if (interleavedSamples.empty()) {
        return true;
    }

    const std::uint64_t newFrames =
        interleavedSamples.size() / channelCount_;
    if (newFrames > (std::numeric_limits<std::uint64_t>::max)() -
            totalInputFrames_) {
        error = "The Ogg Opus sample counter overflowed.";
        return false;
    }
    totalInputFrames_ += newFrames;

    pendingSamples_.insert(
        pendingSamples_.end(),
        interleavedSamples.begin(),
        interleavedSamples.end());

    const std::size_t frameSamples =
        static_cast<std::size_t>(frameSamplesPerChannel_) * channelCount_;
    const std::size_t processLimit = frameSamples * 2U;
    std::size_t offset = 0;

    // Keep one frame buffered. It lets finish() mark the actual last audio
    // page as EOS and trim any zero padding through the final granule position.
    while (pendingSamples_.size() - offset >= processLimit) {
        if (!encodeFrame(pendingSamples_.data() + offset, false, error)) {
            return false;
        }
        offset += frameSamples;
    }

    if (offset != 0) {
        pendingSamples_.erase(
            pendingSamples_.begin(),
            pendingSamples_.begin() + static_cast<std::ptrdiff_t>(offset));
    }

    return true;
}

bool OggOpusEncoder::finish(std::string& error) {
    error.clear();
    if (!active_ || encoder_ == nullptr || !output_.is_open()) {
        error = "The Ogg Opus encoder is not active.";
        return false;
    }

    const std::size_t frameSamples =
        static_cast<std::size_t>(frameSamplesPerChannel_) * channelCount_;

    while (pendingSamples_.size() > frameSamples) {
        if (!encodeFrame(pendingSamples_.data(), false, error)) {
            abort();
            return false;
        }
        pendingSamples_.erase(
            pendingSamples_.begin(),
            pendingSamples_.begin() + static_cast<std::ptrdiff_t>(frameSamples));
    }

    if (pendingSamples_.empty()) {
        // Produce a structurally complete, zero-duration stream if a caller
        // starts and finishes without supplying PCM.
        pendingSamples_.assign(frameSamples, 0);
    } else if (pendingSamples_.size() < frameSamples) {
        pendingSamples_.resize(frameSamples, 0);
    }

    if (!encodeFrame(pendingSamples_.data(), true, error)) {
        abort();
        return false;
    }

    output_.flush();
    const bool writeSucceeded = static_cast<bool>(output_);
    output_.close();
    active_ = false;

    opus_encoder_destroy(encoder_);
    encoder_ = nullptr;

    if (!writeSucceeded) {
        error = "Flushing the final Ogg Opus pages failed.";
        removeIncompleteOutput();
        return false;
    }

    outputMayExist_ = false;
    destination_.clear();
    pendingSamples_.clear();
    return true;
}

void OggOpusEncoder::removeIncompleteOutput() noexcept {
    if (output_.is_open()) {
        output_.close();
    }
    std::error_code ignored;
    if (outputMayExist_ && !destination_.empty()) {
        std::filesystem::remove(destination_, ignored);
    }
    outputMayExist_ = false;
    destination_.clear();
}

void OggOpusEncoder::abort() noexcept {
    active_ = false;
    if (encoder_ != nullptr) {
        opus_encoder_destroy(encoder_);
        encoder_ = nullptr;
    }
    removeIncompleteOutput();
    pendingSamples_.clear();
    totalInputFrames_ = 0;
    encodedInputFrames_ = 0;
    frameSamplesPerChannel_ = 0;
    preSkipSamples48k_ = 0;
    streamSerial_ = 0;
    pageSequence_ = 0;
}

} // namespace spokenloom::audio
